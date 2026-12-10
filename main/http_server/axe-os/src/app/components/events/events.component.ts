import { CommonModule } from '@angular/common';
import { FormsModule } from '@angular/forms';
import { HttpClient } from '@angular/common/http';
import { Component, OnDestroy, OnInit } from '@angular/core';

import { environment } from '../../../environments/environment';

interface MinerEvent {
  id: number;
  time: number;   // unix seconds, 0 when the miner clock was not set
  uptime: number; // seconds since boot
  level: 'info' | 'warn' | 'error';
  message: string;
}

interface EventsResponse {
  newest: number;
  events: MinerEvent[];
}

interface RebootRecord {
  seq: number;
  time: number;        // unix seconds, 0 when the miner clock was not set yet
  totalUptime: number; // lifetime uptime when that boot started
  ranFor: number;      // how long the run before it lasted, -1 when unknown
  reason: string;
}

interface RebootsResponse {
  coredumpBytes: number;
  reboots: RebootRecord[];
}

interface DayRecord {
  day: number;      // local days since 1970-01-01
  hashrate: number; // GH/s average
  power: number;    // W average
  tempMax: number;
  accepted: number;
  rejected: number;
  upMin: number;
}

interface HistPoint { t: number; h: number; p: number; c: number; v: number; f: number; a: number; r: number; }

interface HistChart {
  key: string;
  title: string;
  unit: string;
  color: string;
  line: string;   // SVG polyline points
  min: number;
  max: number;
  last: number;
  decimals: number;
}

const POLL_MS = 5000;
const KEEP = 200;

@Component({
  selector: 'app-events',
  templateUrl: './events.component.html',
  standalone: true,
  imports: [CommonModule, FormsModule],
  styleUrls: ['./events.component.scss']
})
export class EventsComponent implements OnInit, OnDestroy {
  /** newest first */
  public events: MinerEvent[] = [];
  public loaded = false;
  public failed = false;
  public onlyProblems = false;
  public filter: 'all' | 'warn' | 'error' = 'all';
  public query = '';

  /** newest first */
  public reboots: RebootRecord[] = [];
  public coredumpBytes = 0;

  /** newest first */
  public days: DayRecord[] = [];

  /** last 24 hours, one chart per measurement */
  public hist: HistChart[] = [];
  public histSpan = '';

  private lastId = 0;
  private timer?: ReturnType<typeof setInterval>;

  constructor(private http: HttpClient) {}

  ngOnInit(): void {
    this.loadReboots();
    this.loadDays();
    this.loadHistory();
    this.poll();
    this.timer = setInterval(() => this.poll(), POLL_MS);
  }

  ngOnDestroy(): void {
    if (this.timer) {
      clearInterval(this.timer);
    }
  }

  private loadReboots(): void {
    if (environment.mock) {
      return;
    }
    this.http.get<RebootsResponse>('/api/reboots').subscribe({
      next: res => {
        this.reboots = (res.reboots ?? []).slice().reverse();
        this.coredumpBytes = res.coredumpBytes ?? 0;
      },
      error: () => { /* older firmware or unreachable: the card just stays hidden */ }
    });
  }

  private loadDays(): void {
    if (environment.mock) {
      return;
    }
    this.http.get<{ days: DayRecord[] }>('/api/dailylog').subscribe({
      next: res => { this.days = (res.days ?? []).slice().reverse(); },
      error: () => { /* older firmware: the card stays hidden */ }
    });
  }

  private loadHistory(): void {
    if (environment.mock) {
      return;
    }
    this.http.get<{ points: HistPoint[] }>('/api/history').subscribe({
      next: res => this.buildHistory(res.points ?? []),
      error: () => { /* older firmware: the card stays hidden */ }
    });
  }

  private buildHistory(points: HistPoint[]): void {
    if (points.length < 2) {
      this.hist = [];
      return;
    }
    const W = 600, H = 70;
    const end = Math.max(Date.now() / 1000, points[points.length - 1].t);
    const start = end - 86400;
    const specs: { key: string; title: string; unit: string; color: string; get: (p: HistPoint) => number; decimals: number }[] = [
      { key: 'h', title: 'Hashrate', unit: 'TH/s', color: '#22c55e', get: p => p.h / 1000, decimals: 2 },
      { key: 'c', title: 'ASIC temperature', unit: '°C', color: '#f97316', get: p => p.c, decimals: 1 },
      { key: 'p', title: 'Power', unit: 'W', color: '#3b82f6', get: p => p.p, decimals: 1 },
      { key: 'f', title: 'Fan', unit: '%', color: '#a855f7', get: p => p.f, decimals: 0 },
    ];
    this.hist = specs.map(s => {
      const vals = points.map(p => s.get(p));
      let min = Math.min(...vals), max = Math.max(...vals);
      if (max - min < 1e-6) { min -= 1; max += 1; }
      const pad = (max - min) * 0.1;
      min -= pad; max += pad;
      const line = points
        .map((p, i) => `${(Math.max(0, p.t - start) / 86400 * W).toFixed(1)},${(H - (vals[i] - min) / (max - min) * H).toFixed(1)}`)
        .join(' ');
      return { key: s.key, title: s.title, unit: s.unit, color: s.color, line, min: min + pad, max: max - pad, last: vals[vals.length - 1], decimals: s.decimals };
    });
    const first = new Date(Math.max(start, points[0].t) * 1000);
    this.histSpan = 'since ' + first.toLocaleString([], { weekday: 'short', hour: '2-digit', minute: '2-digit' });
  }

  public dayText(d: DayRecord): string {
    return new Date(d.day * 86400000).toLocaleDateString(undefined, { weekday: 'short', day: 'numeric', month: 'short', timeZone: 'UTC' });
  }

  public dayUp(d: DayRecord): string {
    return (d.upMin / 60).toFixed(1) + ' h';
  }

  public dayRejectPct(d: DayRecord): string {
    const t = d.accepted + d.rejected;
    return t > 0 ? (100 * d.rejected / t).toFixed(1) + '%' : '-';
  }

  /** Bar height 0-100 against the best day shown. */
  public bar(d: DayRecord): number {
    const max = Math.max(1, ...this.days.map(x => x.hashrate));
    return Math.round(100 * d.hashrate / max);
  }

  public isProblem(r: RebootRecord): boolean {
    return r.reason.startsWith('crash') || r.reason.startsWith('watchdog') || r.reason.startsWith('brownout');
  }

  public rebootWhen(r: RebootRecord): string {
    return r.time > 0 ? new Date(r.time * 1000).toLocaleString() : 'clock not set yet';
  }

  public ranText(r: RebootRecord): string {
    return r.ranFor >= 0 ? this.duration(r.ranFor) : '-';
  }

  private poll(): void {
    if (environment.mock) {
      this.loaded = true;
      return;
    }
    this.http.get<EventsResponse>('/api/events', { params: { after: this.lastId } }).subscribe({
      next: res => {
        this.failed = false;
        this.loaded = true;
        if (res.newest < this.lastId) {
          // the miner restarted: start again from its fresh log
          this.events = [];
          this.lastId = 0;
          return;
        }
        if (res.events.length) {
          this.events = [...res.events.slice().reverse(), ...this.events].slice(0, KEEP);
          this.lastId = res.newest;
        }
      },
      error: () => {
        this.failed = true;
        this.loaded = true;
      }
    });
  }

  public get shown(): MinerEvent[] {
    const q = this.query.trim().toLowerCase();
    return this.events.filter(e =>
      (this.filter === 'all' || (this.filter === 'warn' ? e.level === 'warn' : e.level === 'error')) &&
      (!q || e.message.toLowerCase().includes(q)));
  }

  public count(level: string): number { return this.events.filter(e => e.level === level).length; }

  public setFilter(f: 'all' | 'warn' | 'error'): void { this.filter = this.filter === f ? 'all' : f; }

  /** How long ago the newest event happened, using the miner's clock when it has one. */
  public get lastText(): string {
    const e = this.events[0];
    if (!e) { return '-'; }
    return e.time > 0 ? this.ago(Date.now() / 1000 - e.time) : 'up ' + this.duration(e.uptime);
  }

  public ago(sec: number): string {
    if (sec < 90) { return Math.max(0, Math.round(sec)) + ' s ago'; }
    if (sec < 5400) { return Math.round(sec / 60) + ' min ago'; }
    if (sec < 172800) { return (sec / 3600).toFixed(1) + ' h ago'; }
    return Math.round(sec / 86400) + ' days ago';
  }

  public rel(e: MinerEvent): string { return e.time > 0 ? this.ago(Date.now() / 1000 - e.time) : ''; }

  public icon(e: MinerEvent): string {
    const m = e.message.toLowerCase();
    if (e.level === 'error') { return 'pi-times-circle'; }
    if (e.level === 'warn') { return 'pi-exclamation-triangle'; }
    if (m.includes('wi-fi') || m.includes('wifi')) { return 'pi-wifi'; }
    if (m.includes('firmware') || m.includes('update')) { return 'pi-download'; }
    if (m.includes('pause') || m.includes('resume')) { return 'pi-pause'; }
    if (m.includes('start') || m.includes('restart') || m.includes('boot')) { return 'pi-power-off'; }
    if (m.includes('pool') || m.includes('stratum')) { return 'pi-server'; }
    if (m.includes('temp') || m.includes('fan')) { return 'pi-sun'; }
    return 'pi-info-circle';
  }

  public when(e: MinerEvent): string {
    if (e.time > 0) {
      return new Date(e.time * 1000).toLocaleString();
    }
    return 'up ' + this.duration(e.uptime);
  }

  private duration(sec: number): string {
    const d = Math.floor(sec / 86400);
    const h = Math.floor((sec % 86400) / 3600);
    const m = Math.floor((sec % 3600) / 60);
    if (d > 0) { return `${d}d ${h}h`; }
    if (h > 0) { return `${h}h ${m}m`; }
    return `${m}m ${sec % 60}s`;
  }

  public levelClass(e: MinerEvent): string {
    return e.level === 'error' ? 'text-red-500' : e.level === 'warn' ? 'text-orange-500' : 'text-secondary';
  }

  public levelLabel(e: MinerEvent): string {
    return e.level === 'error' ? 'Error' : e.level === 'warn' ? 'Warning' : 'Info';
  }
}
