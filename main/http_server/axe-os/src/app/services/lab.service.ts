import { HttpClient } from '@angular/common/http';
import { Injectable, NgZone } from '@angular/core';
import { BehaviorSubject, firstValueFrom, timeout } from 'rxjs';

import { SystemInfo, SystemAsic } from '../generated/models';

export type LabMode = 'measure' | 'voltage' | 'frequency' | 'both' | 'map';
export type LabPreset = 'quick' | 'standard' | 'thorough';
export type LabVerdict = 'baseline' | 'ok' | 'marginal' | 'hot' | 'lost-hash' | 'rejects' | 'aborted';
export type LabPhase = 'idle' | 'settle' | 'measure' | 'restoring' | 'done' | 'stopped' | 'error';

export interface LabConfig {
  mode: LabMode;
  stepMv: number;
  floorMv: number;
  stepMhz: number;
  floorMhz: number;
  preset: LabPreset;
  tempLimit: number;
}

export interface LabStart {
  frequency: number;
  coreVoltage: number;
  absMinCoreVoltage: number;
  absMinFrequency: number;
}

export interface LabResult {
  ts: number;
  freq: number;
  volt: number;
  watts: number;
  ths: number;
  jth: number;
  asicTemp: number;
  vrTemp: number;
  shares: number;
  rejPct: number;
  lossPct: number;
  hwErrPct?: number;
  verdict: LabVerdict;
}

export interface LabState {
  phase: LabPhase;
  idx: number;
  total: number;
  step?: { freq: number; volt: number };
  phaseStart: number;
  phaseSec: number;
  live?: { watts: number; ths: number; temp: number; vr: number };
  message: string;
  startFreq: number;
  startVolt: number;
}

export const LAB_PRESETS: Record<LabPreset, { settle: number; measure: number; label: string }> = {
  quick:    { settle: 120, measure: 180, label: 'Quick (2 + 3 min per step)' },
  standard: { settle: 180, measure: 420, label: 'Standard (3 + 7 min per step)' },
  thorough: { settle: 300, measure: 900, label: 'Thorough (5 + 15 min per step)' },
};

/** The firmware's own protection trips at 75 C (ASIC) and 105 C (regulator). The Lab stops well before. */
export const FIRMWARE_ASIC_LIMIT = 75;
export const FIRMWARE_VR_LIMIT = 105;

const LS_RESULTS = 'bxLabResults';
const LS_ACTIVE = 'bxLabActive';
const LS_CFG = 'bxLabCfg';

/**
 * Efficiency Lab engine. Runs in the browser. It only ever LOWERS frequency and core voltage
 * from the values the miner had when the sweep started, through the normal settings API,
 * and always puts the starting values back at the end. Power comes from the miner's own sensors.
 */
@Injectable({ providedIn: 'root' })
export class LabService {
  public readonly state$ = new BehaviorSubject<LabState>(this.idle());
  public readonly results$ = new BehaviorSubject<LabResult[]>([]);
  /** Set when an earlier sweep may have left the miner on a test setting. */
  public readonly pending$ = new BehaviorSubject<{ freq: number; volt: number } | null>(null);

  public running = false;
  private cancel = false;
  private baseHw: number | undefined;
  private baseRej = 0; // reject rate (%) at the starting setting: the miner's own normal

  constructor(private http: HttpClient, private zone: NgZone) {
    try {
      this.results$.next(JSON.parse(localStorage.getItem(LS_RESULTS) || '[]'));
      const a = JSON.parse(localStorage.getItem(LS_ACTIVE) || 'null');
      if (a && a.freq && a.volt) { this.pending$.next(a); }
    } catch { /* ignore */ }
  }

  public static loadConfig(): Partial<LabConfig> {
    try { return JSON.parse(localStorage.getItem(LS_CFG) || '{}'); } catch { return {}; }
  }

  public static saveConfig(c: LabConfig): void {
    try { localStorage.setItem(LS_CFG, JSON.stringify(c)); } catch { /* ignore */ }
  }

  private idle(): LabState {
    return { phase: 'idle', idx: 0, total: 0, phaseStart: 0, phaseSec: 0, message: '', startFreq: 0, startVolt: 0 };
  }

  private set(p: Partial<LabState>): void {
    this.zone.run(() => this.state$.next({ ...this.state$.value, ...p }));
  }

  private saveResults(): void {
    try { localStorage.setItem(LS_RESULTS, JSON.stringify(this.results$.value.slice(-2000))); } catch { /* ignore */ }
  }

  public clearResults(): void {
    this.results$.next([]);
    this.saveResults();
  }

  public getInfo(): Promise<SystemInfo> {
    return firstValueFrom(this.http.get<SystemInfo>('/api/system/info').pipe(timeout(15000)));
  }

  public getAsic(): Promise<SystemAsic> {
    return firstValueFrom(this.http.get<SystemAsic>('/api/system/asic').pipe(timeout(15000)));
  }

  public buildPlan(cfg: LabConfig, s: LabStart): { freq: number; volt: number; seg?: number }[] {
    const plan: { freq: number; volt: number; seg?: number }[] = [{ freq: s.frequency, volt: s.coreVoltage }];
    const fFloor = Math.max(cfg.floorMhz, s.absMinFrequency || 0, 100);
    const vFloor = Math.max(cfg.floorMv, s.absMinCoreVoltage || 0);
    if (cfg.mode === 'map') {
      // three frequencies (current, one step down, two steps down); at each, voltage is stepped down until unstable
      plan.length = 0;
      for (let k = 0; k < 3; k++) {
        const f = s.frequency - k * cfg.stepMhz;
        if (f < fFloor) { break; }
        let n = 0;
        for (let v = s.coreVoltage; v >= vFloor && n < 7; v -= cfg.stepMv, n++) {
          plan.push({ freq: f, volt: v, seg: k });
        }
      }
    } else if (cfg.mode === 'voltage') {
      for (let v = s.coreVoltage - cfg.stepMv; v >= vFloor && plan.length < 40; v -= cfg.stepMv) {
        plan.push({ freq: s.frequency, volt: v });
      }
    } else if (cfg.mode === 'both') {
      for (let k = 1; plan.length < 12; k++) {
        const f = s.frequency - k * cfg.stepMhz, v = s.coreVoltage - k * cfg.stepMv;
        if (f < fFloor || v < vFloor) { break; }
        plan.push({ freq: f, volt: v });
      }
    } else if (cfg.mode === 'frequency') {
      for (let f = s.frequency - cfg.stepMhz; f >= fFloor && plan.length < 12; f -= cfg.stepMhz) {
        plan.push({ freq: f, volt: s.coreVoltage });
      }
    }
    return plan;
  }

  public estimateSeconds(plan: unknown[], preset: LabPreset): number {
    const p = LAB_PRESETS[preset];
    return plan.length * (p.settle + p.measure);
  }

  public stop(): void {
    if (this.running) { this.cancel = true; }
  }

  public async applySetting(freq: number, volt: number): Promise<void> {
    let last: unknown;
    for (let i = 0; i < 3; i++) {
      try {
        await firstValueFrom(this.http.patch('/api/system', { frequency: freq, coreVoltage: volt }));
        return;
      } catch (e) { last = e; await this.sleep(2000); }
    }
    throw last;
  }

  /** Put the miner back on the settings it had before a sweep. */
  public async restorePending(): Promise<boolean> {
    const p = this.pending$.value;
    if (!p) { return true; }
    try {
      await this.applySetting(p.freq, p.volt);
      try { localStorage.removeItem(LS_ACTIVE); } catch { /* ignore */ }
      this.zone.run(() => this.pending$.next(null));
      return true;
    } catch { return false; }
  }

  private sleep(ms: number): Promise<void> { return new Promise(r => setTimeout(r, ms)); }

  public async start(cfg: LabConfig, s: LabStart): Promise<void> {
    if (this.running) { return; }
    if (cfg.stepMv < 5 || cfg.stepMhz < 5) { return; }
    const plan = this.buildPlan(cfg, s);
    // Re-send the current values first. Nothing changes, but if the OTP login is on this asks for the
    // code now, before the sweep starts, instead of in the middle of a measurement.
    try {
      await this.applySetting(s.frequency, s.coreVoltage);
    } catch {
      this.set({ ...this.idle(), phase: 'error', message: 'Could not talk to the miner (or the one-time code was not accepted). Nothing was changed. Press Start again.' });
      return;
    }
    this.running = true;
    this.cancel = false;
    const orig = { freq: s.frequency, volt: s.coreVoltage };
    try { localStorage.setItem(LS_ACTIVE, JSON.stringify(orig)); } catch { /* ignore */ }
    this.zone.run(() => this.pending$.next(orig));
    this.set({ ...this.idle(), phase: 'settle', total: plan.length, startFreq: orig.freq, startVolt: orig.volt, message: 'Starting...' });

    const tempLimit = Math.min(cfg.tempLimit, FIRMWARE_ASIC_LIMIT - 8);
    const vrLimit = FIRMWARE_VR_LIMIT - 10;
    const preset = LAB_PRESETS[cfg.preset];
    let baseGh = 0;
    let bestJth = 0;
    let stopReason = '';

    try {
      for (let i = 0; i < plan.length && !this.cancel; i++) {
        const step = plan[i];
        if (i > 0) {
          this.set({ idx: i, step, phase: 'settle', phaseStart: Date.now(), phaseSec: preset.settle, message: `Applying ${step.freq} MHz / ${step.volt} mV...` });
          await this.applySetting(step.freq, step.volt);
        } else {
          this.set({ idx: 0, step, phase: 'settle', phaseStart: Date.now(), phaseSec: preset.settle, message: 'Measuring your current settings first...' });
        }
        const expectFactor = (cfg.mode === 'frequency' || cfg.mode === 'both' || cfg.mode === 'map') ? step.freq / orig.freq : 1;
        let r = await this.runStep(i, step, preset, baseGh, expectFactor, tempLimit, vrLimit);
        // reported hashrate is noisy: confirm a doubtful step with a second measurement
        if (i > 0 && !this.cancel && (r.verdict === 'marginal' || r.verdict === 'lost-hash') && r.lossPct < 12) {
          this.set({ message: `Confirming ${step.freq} MHz / ${step.volt} mV with a second measurement...` });
          const r2 = await this.runStep(i, step, { settle: 20, measure: preset.measure }, baseGh, expectFactor, tempLimit, vrLimit);
          r = this.mergeResults(r, r2, baseGh * expectFactor);
        }
        if (i === 0) { baseGh = r.ths * 1000; bestJth = r.jth; }
        this.results$.next([...this.results$.value, r]);
        this.saveResults();
        const seg = step.seg;
        const skipSeg = () => { while (cfg.mode === 'map' && i + 1 < plan.length && plan[i + 1].seg === seg) { i++; } };
        if (r.verdict !== 'ok' && r.verdict !== 'baseline') {
          if (cfg.mode === 'map' && r.verdict !== 'hot' && r.verdict !== 'aborted') {
            skipSeg();
            continue;
          }
          stopReason = this.reasonText(r.verdict, step);
          break;
        }
        if (i > 0 && cfg.mode === 'map') {
          const prev = this.results$.value.filter(x => x.freq === step.freq && x !== r && (x.verdict === 'ok' || x.verdict === 'baseline'));
          const segBest = prev.length ? Math.min(...prev.map(x => x.jth)) : 0;
          if (segBest > 0 && r.jth > segBest * 1.03) { skipSeg(); continue; }
        } else if (i > 0 && bestJth > 0 && r.jth > bestJth * 1.03) {
          stopReason = `Stopped after ${step.freq} MHz / ${step.volt} mV: efficiency is getting worse, so the sweet spot has been passed.`;
          break;
        }
        if (r.jth > 0 && (bestJth === 0 || r.jth < bestJth)) { bestJth = r.jth; }
      }
    } catch (e) {
      stopReason = 'Lost contact with the miner or a setting change failed. ' + ((e as Error)?.message || '');
    }

    this.set({ phase: 'restoring', message: 'Putting your original settings back...' });
    const ok = await this.restorePending();
    this.running = false;
    if (!ok) {
      this.set({ phase: 'error', message: `Could not restore automatically. Set ${orig.freq} MHz / ${orig.volt} mV in Settings, or press Restore below.` });
    } else if (this.cancel) {
      this.set({ phase: 'stopped', message: 'Stopped. Your original settings are back.' });
    } else if (stopReason) {
      this.set({ phase: 'stopped', message: `${stopReason} Original settings restored.` });
    } else {
      this.set({ phase: 'done', message: 'Sweep finished. Original settings restored; apply the best result below if you want it.' });
    }
  }

  private reasonText(v: LabVerdict, s: { freq: number; volt: number }): string {
    const at = `${s.freq} MHz / ${s.volt} mV`;
    switch (v) {
      case 'hot': return `Stopped at ${at}: temperature limit reached.`;
      case 'lost-hash': return `Stopped at ${at}: hashrate dropped clearly, so this is below the stable limit.`;
      case 'marginal': return `Stopped at ${at}: hashrate started to fall (confirmed by a second measurement). The step before it is your lowest safe setting.`;
      case 'rejects': return `Stopped at ${at}: too many rejected shares.`;
      case 'aborted': return `Stopped at ${at}: the miner paused, restarted or went into protection mode.`;
      default: return `Stopped at ${at}.`;
    }
  }

  private mergeResults(a: LabResult, b: LabResult, expectGh: number): LabResult {
    const shares = a.shares + b.shares;
    const rejPct = shares > 0 ? (a.rejPct * a.shares + b.rejPct * b.shares) / shares : 0;
    const ths = (a.ths + b.ths) / 2;
    const watts = (a.watts + b.watts) / 2;
    const lossPct = expectGh > 0 ? Math.max(0, (1 - (ths * 1000) / expectGh) * 100) : 0;
    const hws = [a.hwErrPct, b.hwErrPct].filter((x): x is number => x !== undefined);
    const hwErrPct = hws.length ? hws.reduce((x, y) => x + y, 0) / hws.length : undefined;
    let verdict: LabVerdict = 'ok';
    const bad = [a.verdict, b.verdict].find(v => v === 'hot' || v === 'rejects' || v === 'aborted');
    if (bad) { verdict = bad; }
    else if (lossPct > 8) { verdict = 'lost-hash'; }
    else if (lossPct > 3 || this.hwTooHigh(hwErrPct)) { verdict = 'marginal'; }
    else if (this.rejTooHigh(Math.round((rejPct / 100) * shares), shares)) { verdict = 'rejects'; }
    return {
      ts: b.ts, freq: a.freq, volt: a.volt, watts, ths, jth: ths > 0 ? watts / ths : 0,
      asicTemp: Math.max(a.asicTemp, b.asicTemp), vrTemp: Math.max(a.vrTemp, b.vrTemp),
      shares, rejPct, lossPct, hwErrPct, verdict,
    };
  }

  private async runStep(
    idx: number, step: { freq: number; volt: number }, preset: { settle: number; measure: number },
    baseGh: number, factor: number, tempLimit: number, vrLimit: number,
  ): Promise<LabResult> {
    const t0 = Date.now();
    const settleEnd = t0 + preset.settle * 1000;
    const end = settleEnd + preset.measure * 1000;
    const expectGh = baseGh * factor;
    let measuring = false;
    let acc0 = 0, rej0 = 0, accN = 0, rejN = 0;
    const w: number[] = [], g: number[] = [], t: number[] = [], vr: number[] = [], hw: number[] = [];
    let fails = 0;
    let verdict: LabVerdict = idx === 0 ? 'baseline' : 'ok';

    while (Date.now() < end && !this.cancel) {
      await this.sleep(4000);
      let d: SystemInfo;
      try {
        d = await this.getInfo();
        fails = 0;
      } catch {
        if (++fails >= 5) { throw new Error('No answer from the miner.'); }
        continue;
      }
      const now = Date.now();
      const gh = Number(d.hashRate_1m) || 0;
      const watts = Number(d.power) || 0;
      const asic = Math.max(Number(d.temp) || 0, Number(d.temp2) || 0);
      const vrT = Number(d.vrTemp) || 0;
      accN = d.sharesAccepted; rejN = d.sharesRejected;
      const hwNow = typeof d.errorPercentage === 'number' ? d.errorPercentage : undefined;
      this.set({ live: { watts, ths: gh / 1000, temp: asic, vr: vrT } });

      if (d.overheat_mode || d.miningPaused || d.hardware_fault || d.power_fault) { verdict = 'aborted'; break; }
      if (asic >= tempLimit || vrT >= vrLimit) { verdict = 'hot'; break; }
      if (!measuring && now >= settleEnd) {
        measuring = true; acc0 = accN; rej0 = rejN;
        this.set({ phase: 'measure', phaseStart: now, phaseSec: preset.measure, message: `Measuring ${step.freq} MHz / ${step.volt} mV...` });
      }
      if (measuring) { w.push(watts); g.push(gh); t.push(asic); vr.push(vrT); if (hwNow !== undefined) { hw.push(hwNow); } }
      if (idx > 0 && expectGh > 0 && now - t0 > 90000 && gh < expectGh * 0.85) {
        verdict = 'lost-hash';
        if (!measuring) { w.push(watts); g.push(gh); t.push(asic); vr.push(vrT); }
        break;
      }
      const sh = (accN - acc0) + (rejN - rej0);
      if (measuring && idx > 0 && sh >= 60 && (rejN - rej0) >= 6 && (rejN - rej0) / sh > Math.max(0.06, this.baseRej / 100 * 2 + 0.03)) { verdict = 'rejects'; break; }
    }

    const avg = (a: number[]) => a.length ? a.reduce((x, y) => x + y, 0) / a.length : 0;
    const shares = (accN - acc0) + (rejN - rej0);
    const rejPct = shares > 0 ? ((rejN - rej0) / shares) * 100 : 0;
    const ths = avg(g) / 1000;
    const watts = avg(w);
    const lossPct = expectGh > 0 ? Math.max(0, (1 - avg(g) / expectGh) * 100) : 0;
    const hwErrPct = hw.length ? avg(hw) : undefined;
    if (idx === 0) { this.baseHw = hwErrPct; this.baseRej = rejPct; }
    if (verdict === 'ok' || verdict === 'baseline') {
      if (idx > 0 && lossPct > 8) { verdict = 'lost-hash'; }
      else if (idx > 0 && this.hwTooHigh(hwErrPct)) { verdict = 'marginal'; }
      else if (idx > 0 && lossPct > 3) { verdict = 'marginal'; }
      else if (idx > 0 && this.rejTooHigh(rejN - rej0, shares)) { verdict = 'rejects'; }
      else if (!g.length) { verdict = 'aborted'; }
    }
    return {
      ts: Date.now(), freq: step.freq, volt: step.volt, watts, ths,
      jth: ths > 0 ? watts / ths : 0,
      asicTemp: Math.max(0, ...t), vrTemp: Math.max(0, ...vr),
      shares, rejPct, lossPct, hwErrPct, verdict,
    };
  }

  /**
   * Rejected shares are rare events, so a few of them mean nothing. A step only fails when there are
   * enough shares and enough rejects, and the rate is clearly above what the miner showed at its
   * starting setting (pool and network rejects are not the tuning's fault).
   */
  private rejTooHigh(rejected: number, shares: number): boolean {
    if (shares < 30 || rejected < 4) { return false; }
    const pct = (rejected / shares) * 100;
    return pct > Math.max(2.5, this.baseRej * 2 + 1.5);
  }

  private hwTooHigh(v: number | undefined): boolean {
    return v !== undefined && this.baseHw !== undefined && v > this.baseHw * 2 + 1.0;
  }
}
