import { CommonModule } from '@angular/common';
import { Component, OnDestroy, OnInit } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { Subscription } from 'rxjs';
import { ToastrService } from 'ngx-toastr';

import {
  FIRMWARE_ASIC_LIMIT, LAB_PRESETS, LabConfig, LabMode, LabPreset, LabResult, LabService, LabStart, LabState,
} from '../../services/lab.service';

interface Profile { name: string; freq: number; volt: number; }
const LS_PROFILES = 'bxLabProfiles';

interface Sample { t: number; watts: number; gh: number; temp: number; vr: number; }
interface Trace { key: string; label: string; unit: string; points: string; area: string; lastY: number; min: number; max: number; last: number; }
/** Kept outside the component so the trace survives moving to another page and back. */
const HISTORY: Sample[] = [];
const HISTORY_MAX = 450; // 30 minutes at one sample per 4 s

@Component({
  selector: 'app-lab',
  templateUrl: './lab.component.html',
  standalone: true,
  imports: [CommonModule, FormsModule],
  styles: [`
    .lab-tiles { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 10px; }
    .lab-tile { position: relative; display: flex; flex-direction: column; gap: 2px; padding: 12px 14px 12px 14px; border-radius: 12px; overflow: hidden;
      background: linear-gradient(145deg, rgba(127,127,127,.12), rgba(127,127,127,.04)); border: 1px solid rgba(127,127,127,.22); transition: transform .15s, border-color .15s; }
    .lab-tile:hover { transform: translateY(-2px); border-color: var(--color-primary, #22d3ee); }
    .lab-tile > i { position: absolute; right: 10px; top: 10px; font-size: 1.1rem; color: var(--color-primary, #22d3ee); opacity: .55; }
    .lab-tl { font-size: .75rem; opacity: .7; text-transform: uppercase; letter-spacing: .06em; }
    .lab-tv { font-size: 1.45rem; font-weight: 700; color: var(--color-primary, #22d3ee); text-shadow: 0 0 14px color-mix(in srgb, var(--color-primary, #22d3ee) 60%, transparent); }
    .lab-tv small { font-size: .7rem; font-weight: 500; opacity: .7; text-shadow: none; color: inherit; }
    .lab-svg { width: 100%; height: 90px; display: block; border-radius: 10px; border: 1px solid rgba(127,127,127,.22); background: rgba(127,127,127,.07); }
    .lab-grid { stroke: rgba(127,127,127,.2); stroke-width: 1; stroke-dasharray: 3 4; vector-effect: non-scaling-stroke; }
    .lab-line { stroke: var(--color-primary, #22d3ee); filter: drop-shadow(0 0 4px var(--color-primary, #22d3ee)); }
    @keyframes labPulse { 0% { opacity: 1; transform: scale(1); } 50% { opacity: .35; transform: scale(.8); } 100% { opacity: 1; transform: scale(1); } }
    @keyframes labStripes { from { background-position: 0 0; } to { background-position: 28px 0; } }
    .lab-dot { display: inline-block; width: 12px; height: 12px; border-radius: 50%; background: #22c55e; animation: labPulse 1.2s ease-in-out infinite; }
    .lab-track { height: 14px; background: var(--surface-border); border-radius: 7px; overflow: hidden; }
    .lab-fill { height: 100%; border-radius: 7px; transition: width .9s linear;
      background-color: var(--primary-color);
      background-image: linear-gradient(45deg, rgba(255,255,255,.25) 25%, transparent 25%, transparent 50%, rgba(255,255,255,.25) 50%, rgba(255,255,255,.25) 75%, transparent 75%);
      background-size: 28px 28px; animation: labStripes .8s linear infinite; }
  `]
})
export class LabComponent implements OnInit, OnDestroy {
  public state!: LabState;
  public results: LabResult[] = [];
  public pending: { freq: number; volt: number } | null = null;
  public offline = false;
  public busy = false;
  public now = Date.now();

  public start?: LabStart;
  public stock = { freq: 0, volt: 0 };
  public model = '';
  public freqOptions: number[] = [];
  public voltOptions: number[] = [];

  public live = { watts: 0, ths: 0, temp: 0, vr: 0, rejPct: 0, hwErr: undefined as number | undefined, jth: 0 };

  public cfg: LabConfig = { mode: 'voltage', stepMv: 10, floorMv: 0, stepMhz: 25, floorMhz: 0, preset: 'standard', tempLimit: 66 };
  public readonly presets = LAB_PRESETS;
  public readonly presetKeys: LabPreset[] = ['quick', 'standard', 'thorough'];
  public readonly firmwareLimit = FIRMWARE_ASIC_LIMIT;

  public price = 0.25;
  public currency = '£';
  public profiles: Profile[] = [];
  public newName = '';

  public traces: Trace[] = [];
  private subs: Subscription[] = [];
  private timer?: ReturnType<typeof setInterval>;
  private tick?: ReturnType<typeof setInterval>;

  constructor(private lab: LabService, private toastr: ToastrService) {}

  ngOnInit(): void {
    this.cfg = { ...this.cfg, ...LabService.loadConfig() };
    try { this.profiles = JSON.parse(localStorage.getItem(LS_PROFILES) || '[]'); } catch { this.profiles = []; }
    this.subs.push(this.lab.state$.subscribe(s => {
      const was = this.state?.phase;
      this.state = s;
      if ((was === 'settle' || was === 'measure' || was === 'restoring') && (s.phase === 'done' || s.phase === 'stopped')) {
        this.autoSaveBest();
      }
    }));
    this.subs.push(this.lab.results$.subscribe(r => this.results = r));
    this.subs.push(this.lab.pending$.subscribe(p => this.pending = p));
    this.traces = this.buildTraces();
    this.loadAsic();
    this.poll();
    this.timer = setInterval(() => this.poll(), 4000);
    this.tick = setInterval(() => this.now = Date.now(), 1000);
  }

  ngOnDestroy(): void {
    this.subs.forEach(s => s.unsubscribe());
    if (this.timer) { clearInterval(this.timer); }
    if (this.tick) { clearInterval(this.tick); }
  }

  private async loadAsic(): Promise<void> {
    try {
      const a = await this.lab.getAsic();
      this.model = a.ASICModel;
      this.stock = { freq: a.defaultFrequency, volt: a.defaultVoltage };
      this.freqOptions = a.frequencyOptions || [];
      this.voltOptions = a.voltageOptions || [];
    } catch { /* the lab still works without it */ }
  }

  private async poll(): Promise<void> {
    try {
      const d = await this.lab.getInfo();
      this.offline = false;
      const gh = Number(d.hashRate_1m) || 0;
      const w = Number(d.power) || 0;
      const sh = (d.sharesAccepted || 0) + (d.sharesRejected || 0);
      this.live = {
        watts: w, ths: gh / 1000, temp: Math.max(Number(d.temp) || 0, Number(d.temp2) || 0), vr: Number(d.vrTemp) || 0,
        rejPct: sh > 0 ? (d.sharesRejected / sh) * 100 : 0,
        hwErr: typeof d.errorPercentage === 'number' ? d.errorPercentage : undefined,
        jth: gh > 0 ? w / (gh / 1000) : 0
      };
      HISTORY.push({ t: Date.now(), watts: w, gh, temp: this.live.temp, vr: this.live.vr });
      if (HISTORY.length > HISTORY_MAX) { HISTORY.shift(); }
      this.traces = this.buildTraces();
      // keep the starting values fixed while a sweep is running
      if (!this.lab.running) {
        this.start = {
          frequency: d.frequency,
          coreVoltage: d.coreVoltage,
          absMinCoreVoltage: this.voltOptions.length ? Math.min(...this.voltOptions) : 0,
          absMinFrequency: this.freqOptions.length ? Math.min(...this.freqOptions) : 0
        };
      }
    } catch {
      this.offline = true;
    }
  }

  private buildTraces(): Trace[] {
    const defs: { key: keyof Sample; label: string; unit: string; scale: number }[] = [
      { key: 'watts', label: 'Power', unit: 'W', scale: 1 },
      { key: 'gh', label: 'Hashrate', unit: 'TH/s', scale: 0.001 },
      { key: 'temp', label: 'ASIC temperature', unit: '°C', scale: 1 },
      { key: 'vr', label: 'Regulator temperature', unit: '°C', scale: 1 },
    ];
    const n = HISTORY.length;
    return defs.map(d => {
      const v = HISTORY.map(h => (h[d.key] as number) * d.scale);
      let min = Math.min(...v), max = Math.max(...v);
      if (max - min < 0.5 * (d.unit === 'TH/s' ? 0.01 : 1)) { min -= 0.5; max += 0.5; } // avoid a flat divide-by-zero
      const pts = v.map((y, i) => `${n > 1 ? (i / (n - 1)) * 300 : 0},${(78 - ((y - min) / (max - min)) * 72).toFixed(1)}`).join(' ');
      const lastY = Number((78 - ((v[n - 1] - min) / (max - min)) * 72).toFixed(1));
      const area = `0,80 ${pts} 300,80`;
      return { key: d.key as string, label: d.label, unit: d.unit, points: pts, area, lastY, min, max, last: v[n - 1] };
    });
  }

  public get traceMinutes(): number {
    return HISTORY.length > 1 ? Math.round((HISTORY[HISTORY.length - 1].t - HISTORY[0].t) / 60000) : 0;
  }

  public get isRunning(): boolean { return this.lab.running; }

  public setMode(m: LabMode): void {
    this.cfg.mode = m;
    LabService.saveConfig(this.cfg);
  }

  public get plan(): { freq: number; volt: number }[] {
    return this.start ? this.lab.buildPlan(this.cfg, this.start) : [];
  }

  public get estimateMin(): number {
    return Math.round(this.lab.estimateSeconds(this.plan, this.cfg.preset) / 60);
  }

  public get tempLimitEffective(): number {
    return Math.min(this.cfg.tempLimit, this.firmwareLimit - 8);
  }

  public async begin(): Promise<void> {
    if (!this.start || this.isRunning) { return; }
    if (this.cfg.mode === 'measure') {
      // measure only: a single step, nothing is changed
    }
    const msg = `Start the sweep?\n\nIt will test ${this.plan.length} setting${this.plan.length === 1 ? '' : 's'} (about ${this.estimateMin} minutes), only ever LOWER than ${this.start.frequency} MHz / ${this.start.coreVoltage} mV, and put those values back at the end.\n\nKeep this page open and the miner powered. Mining continues during the test.`;
    if (!window.confirm(msg)) { return; }
    LabService.saveConfig(this.cfg);
    this.lab.start(this.cfg, this.start);
  }

  public stop(): void { this.lab.stop(); }

  public async restoreStart(): Promise<void> {
    this.busy = true;
    const ok = await this.lab.restorePending();
    this.busy = false;
    if (ok) { this.toastr.success('Starting settings restored'); } else { this.toastr.error('Could not restore. Set them in Settings.'); }
  }

  public async applyResult(r: LabResult): Promise<void> {
    if (this.isRunning || this.busy) { return; }
    if (!window.confirm(`Set the miner to ${r.freq} MHz / ${r.volt} mV?\n\nThis was measured at ${r.jth.toFixed(2)} J/TH and ${r.asicTemp.toFixed(0)} C. Watch the Events page afterwards.`)) { return; }
    this.busy = true;
    try {
      await this.lab.applySetting(r.freq, r.volt);
      this.toastr.success(`Now running ${r.freq} MHz / ${r.volt} mV`);
    } catch {
      this.toastr.error('Could not change the setting');
    }
    this.busy = false;
  }

  public async backToStock(): Promise<void> {
    if (!this.stock.freq || this.isRunning) { return; }
    if (!window.confirm(`Set the miner back to stock: ${this.stock.freq} MHz / ${this.stock.volt} mV?`)) { return; }
    this.busy = true;
    try { await this.lab.applySetting(this.stock.freq, this.stock.volt); this.toastr.success('Back on stock settings'); }
    catch { this.toastr.error('Could not change the setting'); }
    this.busy = false;
  }

  public clearResults(): void { this.lab.clearResults(); }

  public downloadCsv(): void {
    const head = 'time,freq_mhz,volt_mv,watts,ths,j_per_th,asic_c,vr_c,shares,reject_pct,loss_pct,hw_err_pct,verdict';
    const rows = this.results.map(r => [new Date(r.ts).toISOString(), r.freq, r.volt, r.watts.toFixed(2), r.ths.toFixed(3), r.jth.toFixed(3),
      r.asicTemp.toFixed(1), r.vrTemp.toFixed(1), r.shares, r.rejPct.toFixed(2), r.lossPct.toFixed(1), r.hwErrPct !== undefined ? r.hwErrPct.toFixed(2) : '', r.verdict].join(','));
    const blob = new Blob([[head, ...rows].join('\n')], { type: 'text/csv' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'efficiency-lab.csv';
    a.click();
    URL.revokeObjectURL(a.href);
  }

  /** Lowest J/TH among results that were stable. */
  public get best(): LabResult | undefined {
    const ok = this.results.filter(r => (r.verdict === 'ok' || r.verdict === 'baseline') && r.jth > 0);
    return ok.length ? ok.reduce((a, b) => (b.jth < a.jth ? b : a)) : undefined;
  }

  public isBest(r: LabResult): boolean { return !!this.best && r === this.best; }

  public verdictText(v: string): string {
    switch (v) {
      case 'baseline': return 'Starting point';
      case 'ok': return 'Stable';
      case 'marginal': return 'Borderline';
      case 'hot': return 'Too hot';
      case 'lost-hash': return 'Lost hashrate';
      case 'rejects': return 'Rejects';
      default: return 'Interrupted';
    }
  }

  public verdictClass(v: string): string {
    return v === 'ok' || v === 'baseline' ? 'text-green-500' : v === 'marginal' ? 'text-orange-500' : 'text-red-500';
  }

  public get progressPct(): number {
    const s = this.state;
    if (!s || !s.phaseSec) { return 0; }
    return Math.min(100, Math.max(0, ((this.now - s.phaseStart) / (s.phaseSec * 1000)) * 100));
  }

  public get phaseLabel(): string {
    const p = this.state?.phase;
    return p === 'settle' ? 'Settling (letting the miner stabilise)'
      : p === 'measure' ? 'Measuring'
      : p === 'restoring' ? 'Putting your original settings back'
      : '';
  }

  /** Seconds left in the current phase. */
  public get phaseLeftSec(): number {
    const s = this.state;
    if (!s || !s.phaseSec) { return 0; }
    return Math.max(0, Math.round(s.phaseSec - (this.now - s.phaseStart) / 1000));
  }

  /** How far through the whole sweep we are (0-100). The sweep may stop early, so this is the most it can take. */
  public get overallPct(): number {
    const s = this.state;
    if (!s || !s.total) { return 0; }
    const pre = LAB_PRESETS[this.cfg.preset];
    const stepSec = pre.settle + pre.measure;
    const inPhase = Math.min(s.phaseSec, Math.max(0, (this.now - s.phaseStart) / 1000));
    const within = s.phase === 'measure' ? pre.settle + inPhase : s.phase === 'settle' ? inPhase : 0;
    return Math.min(100, ((s.idx * stepSec + within) / (s.total * stepSec)) * 100);
  }

  /** Most time left for the whole sweep, in minutes. */
  public get leftMin(): number {
    const s = this.state;
    if (!s || !s.total) { return 0; }
    const pre = LAB_PRESETS[this.cfg.preset];
    const stepSec = pre.settle + pre.measure;
    const afterThis = (s.total - s.idx - 1) * stepSec;
    const thisStep = s.phase === 'settle' ? this.phaseLeftSec + pre.measure : s.phase === 'measure' ? this.phaseLeftSec : 0;
    return Math.ceil((afterThis + thisStep) / 60);
  }

  public get isActive(): boolean {
    const p = this.state?.phase;
    return this.isRunning && (p === 'settle' || p === 'measure' || p === 'restoring');
  }

  public get monthlyCost(): number { return (this.live.watts / 1000) * 24 * 30 * this.price; }

  /** When a sweep ends, keep its most efficient stable point as a Quick profile (saved in this browser; nothing is applied). */
  private autoSaveBest(): void {
    const b = this.best;
    if (!b) { return; }
    const name = `Lab best ${b.freq} MHz / ${b.volt} mV`;
    if (this.profiles.some(p => p.name === name)) { return; }
    this.profiles = [...this.profiles, { name, freq: b.freq, volt: b.volt }].slice(-12);
    try { localStorage.setItem(LS_PROFILES, JSON.stringify(this.profiles)); } catch { /* ignore */ }
    this.toastr.success(`Saved "${name}" (${b.jth.toFixed(2)} J/TH). Pick it from Quick profile on the dashboard.`);
  }

  public saveProfile(): void {
    const name = this.newName.trim();
    if (!name || !this.start) { return; }
    this.profiles = [...this.profiles.filter(p => p.name !== name), { name, freq: this.start.frequency, volt: this.start.coreVoltage }].slice(-12);
    try { localStorage.setItem(LS_PROFILES, JSON.stringify(this.profiles)); } catch { /* ignore */ }
    this.newName = '';
    this.toastr.success(`Saved "${name}" in this browser`);
  }

  public async useProfile(p: Profile): Promise<void> {
    if (this.isRunning || this.busy) { return; }
    if (!window.confirm(`Set the miner to "${p.name}": ${p.freq} MHz / ${p.volt} mV?`)) { return; }
    this.busy = true;
    try { await this.lab.applySetting(p.freq, p.volt); this.toastr.success(`Now running ${p.name}`); }
    catch { this.toastr.error('Could not change the setting'); }
    this.busy = false;
  }

  public deleteProfile(p: Profile): void {
    this.profiles = this.profiles.filter(x => x !== p);
    try { localStorage.setItem(LS_PROFILES, JSON.stringify(this.profiles)); } catch { /* ignore */ }
  }
}
