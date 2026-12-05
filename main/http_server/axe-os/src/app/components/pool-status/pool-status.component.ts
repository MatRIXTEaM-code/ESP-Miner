import { CommonModule } from '@angular/common';
import { ChangeDetectionStrategy, ChangeDetectorRef, Component, OnDestroy, OnInit } from '@angular/core';
import { Subscription, catchError, of, switchMap, timer } from 'rxjs';
import { SystemApiService } from 'src/app/services/system.service';
import { SystemInfo } from 'src/app/generated/models';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { LiveDataService } from 'src/app/services/live-data.service';

const CIRC = 2 * Math.PI * 40;
const KEEP = 60;

@Component({
  selector: 'app-pool-status',
  templateUrl: './pool-status.component.html',
  styleUrls: ['./pool-status.component.scss'],
  changeDetection: ChangeDetectionStrategy.OnPush,
  standalone: true,
  imports: [CommonModule]
})
export class PoolStatusComponent implements OnInit, OnDestroy {
  public info?: SystemInfo;
  public pings: number[] = [];
  public path = '';
  public area = '';
  public minPing = 0;
  public maxPing = 0;
  public avgPing = 0;
  public bars: { h: number; acc: number; rej: number }[] = [];
  public barMax = 0;
  public lastShare = '';
  private sub?: Subscription;
  private histSub?: Subscription;

  constructor(private live: LiveDataService, private cdr: ChangeDetectorRef, private system: SystemApiService) {}

  ngOnInit(): void {
    this.sub = this.live.info$.subscribe(i => {
      this.info = i;
      const p = Number(i.responseTime);
      if (p > 0 && isFinite(p)) {
        this.pings = [...this.pings, p].slice(-KEEP);
        this.buildPath();
      }
      this.cdr.markForCheck();
    });

    this.histSub = timer(0, 30000).pipe(
      switchMap(() => this.system.getShareHistory().pipe(catchError(() => of(null))))
    ).subscribe(h => {
      if (h && Array.isArray(h.accepted)) { this.buildBars(h.accepted, h.rejected || []); }
      this.cdr.markForCheck();
    });
  }

  ngOnDestroy(): void { this.sub?.unsubscribe(); this.histSub?.unsubscribe(); }

  /** Group the per-minute history into 10-minute bars, newest on the right. */
  private buildBars(acc: number[], rej: number[]): void {
    const n = acc.length;
    if (n === 0) { this.bars = []; this.lastShare = ''; return; }
    const GROUP = 10;
    const out: { h: number; acc: number; rej: number }[] = [];
    for (let end = n; end > 0; end -= GROUP) {
      const start = Math.max(0, end - GROUP);
      let a = 0, r = 0;
      for (let i = start; i < end; i++) { a += Number(acc[i]) || 0; r += Number(rej[i]) || 0; }
      out.unshift({ h: 0, acc: a, rej: r });
    }
    this.barMax = Math.max(1, ...out.map(b => b.acc + b.rej));
    this.bars = out.map(b => ({ ...b, h: Math.round(((b.acc + b.rej) / this.barMax) * 100) }));
    let ago = -1;
    for (let i = n - 1; i >= 0; i--) { if ((Number(acc[i]) || 0) > 0) { ago = n - 1 - i; break; } }
    this.lastShare = ago < 0 ? `none in the last ${n} min` : ago === 0 ? 'under a minute ago' : `${ago} min ago`;
  }

  private buildPath(): void {
    const a = this.pings;
    if (a.length < 2) { this.path = ''; this.area = ''; return; }
    this.minPing = Math.min(...a);
    this.maxPing = Math.max(...a);
    this.avgPing = a.reduce((s, v) => s + v, 0) / a.length;
    const span = Math.max(this.maxPing - this.minPing, 5);
    const pts = a.map((v, i) => `${(i / (KEEP - 1)) * 200 + (KEEP - a.length) / (KEEP - 1) * 200},${46 - ((v - this.minPing) / span) * 40}`);
    this.path = 'M' + pts.join(' L');
    const first = pts[0].split(',')[0];
    const last = pts[pts.length - 1].split(',')[0];
    this.area = `${this.path} L${last},50 L${first},50 Z`;
  }

  public get fallback(): boolean { return !!this.info?.isUsingFallbackStratum; }
  public get host(): string {
    const i = this.info;
    if (!i) { return ''; }
    return this.fallback ? `${i.fallbackStratumURL}:${i.fallbackStratumPort}` : `${i.stratumURL}:${i.stratumPort}`;
  }
  public get ping(): number { return Number(this.info?.responseTime) || 0; }
  public get pingCls(): string { return this.ping === 0 ? 'ok' : this.ping < 100 ? 'good' : this.ping < 300 ? 'ok' : 'bad'; }
  public get accepted(): number { return Number(this.info?.sharesAccepted) || 0; }
  public get rejected(): number { return Number(this.info?.sharesRejected) || 0; }
  public get acceptPct(): number {
    const t = this.accepted + this.rejected;
    return t > 0 ? (this.accepted / t) * 100 : 100;
  }
  public get acceptCls(): string { return this.acceptPct >= 99 ? 'good' : this.acceptPct >= 96 ? 'ok' : 'bad'; }
  public dash(pct: number): string { return `${Math.max(0, Math.min(100, pct)) / 100 * CIRC} ${CIRC}`; }
  public diff(v: number | undefined): string { return DiffSuffixPipe.transform(Number(v) || 0); }
  public get netDiff(): string { return this.diff(this.info?.networkDifficulty); }
  public get poolDiff(): string { return this.diff(this.info?.poolDifficulty); }
  public get bestSession(): string { return this.diff(this.info?.bestSessionDiff); }
  public get best(): string { return this.diff(this.info?.bestDiff); }
  /** How close the best share this run is to a block, in percent. Mostly a bit of fun. */
  public get blockPct(): number {
    const n = Number(this.info?.networkDifficulty) || 0;
    return n > 0 ? ((Number(this.info?.bestDiff) || 0) / n) * 100 : 0;
  }
}
