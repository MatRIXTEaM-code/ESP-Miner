import { CommonModule } from '@angular/common';
import { HttpClient } from '@angular/common/http';
import { Component, Input, OnChanges } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { SystemInfo } from 'src/app/generated/models';

interface Profile { name: string; freq: number; volt: number; }
interface Ring { label: string; pct: number; text: string; sub: string; cls: string; }

const LS_PROFILES = 'bxLabProfiles';
/** Reference chip temperature for the ring. The miner throttles well before it gets here. */
const TEMP_REF_C = 75;
const CIRC = 2 * Math.PI * 40;

@Component({
  selector: 'app-dash-rings',
  templateUrl: './dash-rings.component.html',
  styleUrls: ['./dash-rings.component.scss'],
  standalone: true,
  imports: [CommonModule, FormsModule]
})
export class DashRingsComponent implements OnChanges {
  @Input() info?: SystemInfo;

  public rings: Ring[] = [];
  public profiles: Profile[] = [];
  public selected = '';
  public busy = false;

  constructor(private http: HttpClient, private toastr: ToastrService) {}

  ngOnChanges(): void {
    this.rings = this.buildRings();
  }

  private loadProfiles(): void {
    try {
      const raw = JSON.parse(localStorage.getItem(LS_PROFILES) || '[]');
      this.profiles = Array.isArray(raw) ? raw.filter(p => p && typeof p.name === 'string' && p.freq > 0 && p.volt > 0) : [];
    } catch { this.profiles = []; }
  }

  public refreshProfiles(): void { this.loadProfiles(); }

  public dash(pct: number): string {
    return `${Math.max(0, Math.min(100, pct)) / 100 * CIRC} ${CIRC}`;
  }

  private buildRings(): Ring[] {
    const i = this.info;
    if (!i) { return []; }
    this.loadProfiles();
    const hr = Number(i.hashRate) || 0;
    const exp = Number(i.expectedHashrate) || 0;
    const hrPct = exp > 0 ? (hr / exp) * 100 : 0;
    const temp = Number(i.temp) || 0;
    const tempPct = (temp / TEMP_REF_C) * 100;
    const power = Number(i.power) || 0;
    const maxP = Number(i.maxPower) || 0;
    const powerPct = maxP > 0 ? (power / maxP) * 100 : 0;
    return [
      { label: 'Hashrate', pct: Math.min(hrPct, 100), text: this.fmtHash(hr),
        sub: exp > 0 ? `${hrPct.toFixed(0)}% of ${this.fmtHash(exp)} expected` : 'no expected value',
        cls: exp <= 0 ? 'good' : hrPct < 85 ? 'bad' : hrPct < 95 ? 'ok' : 'good' },
      { label: 'Temperature', pct: tempPct, text: temp.toFixed(1) + ' °C', sub: `of ${TEMP_REF_C} °C`,
        cls: tempPct > 90 ? 'bad' : tempPct > 80 ? 'ok' : 'good' },
      { label: 'Power', pct: powerPct, text: power.toFixed(1) + ' W',
        sub: maxP > 0 ? `of ${maxP.toFixed(0)} W limit` : 'draw',
        cls: powerPct > 90 ? 'bad' : powerPct > 75 ? 'ok' : 'good' }
    ];
  }

  private fmtHash(gh: number): string {
    return gh >= 1000 ? (gh / 1000).toFixed(2) + ' TH/s' : gh.toFixed(0) + ' GH/s';
  }

  public get current(): string {
    const i = this.info;
    if (!i) { return ''; }
    // The dashboard hands us volts (its own mapping divides by 1000); the API itself uses mV.
    const mv = i.coreVoltage > 0 && i.coreVoltage < 10 ? i.coreVoltage * 1000 : i.coreVoltage;
    return `${Math.round(i.frequency)} MHz / ${Math.round(mv)} mV`;
  }

  public apply(): void {
    const p = this.profiles.find(x => x.name === this.selected);
    if (!p || this.busy) { return; }
    if (!window.confirm(`Set the miner to "${p.name}": ${p.freq} MHz / ${p.volt} mV?\n\nCurrently ${this.current}.`)) { return; }
    this.busy = true;
    this.http.patch('/api/system', { frequency: p.freq, coreVoltage: p.volt }).subscribe({
      next: () => { this.busy = false; this.toastr.success(`Now running ${p.name}`); },
      error: () => { this.busy = false; this.toastr.error('Could not change the setting'); }
    });
  }
}
