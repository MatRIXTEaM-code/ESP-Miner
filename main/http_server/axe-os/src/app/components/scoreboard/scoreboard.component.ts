import { Component, OnInit, OnDestroy } from '@angular/core';
import { Observable, Subject, merge, switchMap, map, shareReplay, timer, takeUntil, finalize, forkJoin, catchError, of } from 'rxjs';
import { SystemApiService } from 'src/app/services/system.service';
import { LoadingService } from 'src/app/services/loading.service';
import { LocalStorageService } from 'src/app/local-storage.service';
import { ISystemScoreboardEntry } from 'src/models/ISystemScoreboard';

export interface ScorePoint { x: number; y: number; r: number; best: boolean; label: string; }
export interface RateBar { x: number; w: number; yAcc: number; hAcc: number; yRej: number; hRej: number; acc: number; rej: number; }
export interface RateView { bars: RateBar[]; acc: number; rej: number; pct: number; maxY: number; perMin: number; yTicks: { y: number; label: string }[]; minutes: number; }
export interface XTick { x: number; label: string; }
export interface ScoreStats {
  best: number; count: number; average: number; median: number; lastHour: number; newestAgo: number;
  netDiff: number; netPct: number; closeness: number; points: ScorePoint[]; tMin: number; tMax: number; yTicks: { y: number; label: string }[];
  xTicks: XTick[]; stepLine: string; stepArea: string; bestPt: ScorePoint | null; plotBottom: number;
}

const SWARM_SORTING = 'SCOREBOARD_SORTING';

@Component({
  selector: 'app-scoreboard',
  templateUrl: './scoreboard.component.html',
  styleUrls: ['./scoreboard.component.scss'],
  standalone: false
})
export class ScoreboardComponent implements OnInit, OnDestroy {
  public scoreboard$: Observable<ISystemScoreboardEntry[]>;
  public stats$: Observable<ScoreStats | null>;
  public rate$: Observable<RateView | null>;
  public readonly W = 800;
  public readonly H = 220;
  public sortField: string = '';
  public sortDirection: 'asc' | 'desc' = 'asc';

  private refresh$ = new Subject<void>();
  private destroy$ = new Subject<void>();

  constructor(
    private systemService: SystemApiService,
    private loadingService: LoadingService,
    private localStorageService: LocalStorageService,
  ) {
    const storedSorting = this.localStorageService.getObject(SWARM_SORTING) ?? {
      sortField: 'rank',
      sortDirection: 'asc'
    };
    this.sortField = storedSorting.sortField;
    this.sortDirection = storedSorting.sortDirection;

    const raw$ = merge(timer(0, 5000), this.refresh$).pipe(
      switchMap(() => forkJoin({
        data: this.systemService.getScoreboard(),
        netDiff: this.systemService.getInfo().pipe(map(i => Number(i?.networkDifficulty) || 0), catchError(() => of(0)))
      }).pipe(finalize(() => this.loadingService.loading$.next(false)))),
      shareReplay({refCount: true, bufferSize: 1}),
      takeUntil(this.destroy$)
    );

    this.scoreboard$ = raw$.pipe(
      map(({ data }) => data.map((entry, index) => ({
        ...entry,
        rank: index,
        since: (Date.now() / 1000) - entry.ntime
      }))),
      map(data => this.sortData(data, this.sortField, this.sortDirection))
    );

    this.stats$ = raw$.pipe(map(({ data, netDiff }) => this.buildStats(data, netDiff)));
    this.rate$ = timer(0, 30000).pipe(
      switchMap(() => this.systemService.getShareHistory().pipe(catchError(() => of(null)))),
      map(h => this.buildRate(h)),
      takeUntil(this.destroy$)
    );
  }

  /** Rank-ordered copy (best first), independent of the table sorting. */
  public top<T extends { difficulty: number }>(entries: T[]): T[] {
    return [...entries].sort((a, b) => b.difficulty - a.difficulty).slice(0, 3);
  }

  /** Width of the little bar in the table: log scale relative to the best share. */
  public bar(d: number, best: number): number {
    if (!d || !best) { return 0; }
    const lo = Math.log10(Math.max(1, best)) - 3;
    return Math.max(4, Math.min(100, ((Math.log10(Math.max(1, d)) - lo) / (Math.log10(Math.max(1, best)) - lo)) * 100));
  }

  public ago(sec: number): string {
    if (sec < 90) { return Math.max(0, Math.round(sec)) + ' s ago'; }
    if (sec < 5400) { return Math.round(sec / 60) + ' min ago'; }
    if (sec < 172800) { return (sec / 3600).toFixed(1) + ' h ago'; }
    return Math.round(sec / 86400) + ' days ago';
  }

  private buildStats(data: { difficulty: number; ntime: number }[], netDiff: number): ScoreStats | null {
    if (!data?.length) { return null; }
    const now = Date.now() / 1000;
    const diffs = data.map(d => d.difficulty).sort((a, b) => a - b);
    const best = diffs[diffs.length - 1];
    const sum = diffs.reduce((a, b) => a + b, 0);
    const median = diffs[Math.floor(diffs.length / 2)];
    const newest = Math.max(...data.map(d => d.ntime));
    const tMin = Math.min(...data.map(d => d.ntime));
    const tMax = Math.max(newest, tMin + 60);
    const yMaxLog = Math.log10(best) + 0.25;
    const yMinLog = Math.max(0, Math.floor(Math.log10(diffs[0])) - 0.2);
    const PX = 50, PY = 12, w = this.W - PX - 14, h = this.H - PY - 28;
    const points: ScorePoint[] = data.map(d => ({
      x: PX + ((d.ntime - tMin) / (tMax - tMin)) * w,
      y: PY + (1 - (Math.log10(d.difficulty) - yMinLog) / (yMaxLog - yMinLog)) * h,
      r: d.difficulty === best ? 5 : 2.6,
      best: d.difficulty === best,
      label: ''
    }));
    const yTicks: { y: number; label: string }[] = [];
    for (let e = Math.ceil(yMinLog); e <= Math.floor(yMaxLog); e++) {
      yTicks.push({ y: PY + (1 - (e - yMinLog) / (yMaxLog - yMinLog)) * h, label: this.fmt(Math.pow(10, e)) });
    }
    // running best: a stepped line that only ever climbs
    const sorted = [...points].sort((a, b) => a.x - b.x);
    const right = this.W - 14, bottom = PY + h;
    let stepLine = '', runY = Infinity;
    for (const p of sorted) {
      if (!stepLine) { stepLine = `M${p.x.toFixed(1)},${p.y.toFixed(1)}`; runY = p.y; }
      else if (p.y < runY) { stepLine += ` H${p.x.toFixed(1)} V${p.y.toFixed(1)}`; runY = p.y; }
    }
    stepLine += ` H${right}`;
    const stepArea = sorted.length ? `${stepLine} V${bottom} H${sorted[0].x.toFixed(1)} Z` : '';
    const xTicks: XTick[] = [];
    for (let i = 0; i <= 4; i++) {
      xTicks.push({ x: PX + (w * i) / 4, label: this.timeLabel(tMin + ((tMax - tMin) * i) / 4) });
    }
    return {
      xTicks, stepLine, stepArea, plotBottom: bottom, bestPt: points.find(p => p.best) ?? null,
      best, count: data.length, average: sum / data.length, median,
      lastHour: data.filter(d => now - d.ntime < 3600).length,
      newestAgo: now - newest,
      netDiff, netPct: netDiff > 0 ? (best / netDiff) * 100 : 0,
      closeness: netDiff > 0 ? Math.min(100, (Math.log10(best) / Math.log10(netDiff)) * 100) : 0,
      points, tMin, tMax, yTicks
    };
  }

  private buildRate(h: { accepted: number[]; rejected: number[] } | null): RateView | null {
    if (!h || !h.accepted || h.accepted.length < 2) { return null; }
    const n = h.accepted.length;
    const PX = 40, PY = 10, w = this.W - PX - 14, ht = 150 - PY - 24;
    const tot = h.accepted.map((a, i) => a + (h.rejected[i] || 0));
    const maxV = Math.max(4, Math.ceil(Math.max(...tot) * 1.15));
    const slot = w / n;
    const bars: RateBar[] = h.accepted.map((a, i) => {
      const r = h.rejected[i] || 0;
      const hAcc = (a / maxV) * ht, hRej = (r / maxV) * ht;
      return { x: PX + i * slot + slot * 0.12, w: Math.max(1.5, slot * 0.76), acc: a, rej: r,
        yAcc: PY + ht - hAcc, hAcc, yRej: PY + ht - hAcc - hRej, hRej };
    });
    const acc = h.accepted.reduce((s, v) => s + v, 0);
    const rej = h.rejected.reduce((s, v) => s + v, 0);
    const yTicks = [0, 0.5, 1].map(f => ({ y: PY + ht - f * ht, label: Math.round(f * maxV).toString() }));
    return { bars, acc, rej, pct: acc + rej > 0 ? (rej / (acc + rej)) * 100 : 0, maxY: maxV, perMin: acc / n, yTicks, minutes: n };
  }

  public Date_now(): number { return Date.now(); }

  public fmt(v: number): string {
    const s = ['', 'K', 'M', 'G', 'T', 'P'];
    const p = Math.max(0, Math.min(5, Math.floor(Math.log10(Math.max(1, v)) / 3)));
    const x = v / Math.pow(1000, p);
    return (p > 0 ? x.toFixed(x >= 100 ? 0 : 1) : x.toFixed(0)) + s[p];
  }

  public timeLabel(t: number): string {
    return new Date(t * 1000).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
  }

  sortBy(field: string) {
    this.sortDirection = this.sortField === field
      ? this.sortDirection === 'asc' ? 'desc' : 'asc'
      : 'asc';
    this.sortField = field;

    this.localStorageService.setObject(SWARM_SORTING, {
      sortField: this.sortField,
      sortDirection: this.sortDirection
    });
    this.refresh$.next();
  }

  private sortData(data: ISystemScoreboardEntry[], field: string, direction: 'asc' | 'desc'): ISystemScoreboardEntry[] {
    if (!data || !field) {
      return data;
    }

    return [...data].sort((a, b) => {
      let valueA = a[field as keyof ISystemScoreboardEntry];
      let valueB = b[field as keyof ISystemScoreboardEntry];

      if (valueA < valueB) {
        return direction === 'asc' ? -1 : 1;
      } else if (valueA > valueB) {
        return direction === 'asc' ? 1 : -1;
      }
      return 0;
    });
  }

  ngOnInit() {
    this.loadingService.loading$.next(true);
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
