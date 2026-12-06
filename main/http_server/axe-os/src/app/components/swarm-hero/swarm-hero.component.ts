import { CommonModule } from '@angular/common';
import { ChangeDetectorRef, Component, Input, OnChanges, OnDestroy } from '@angular/core';

interface Lane {
  name: string; model: string; color: string; ghs: number; widthPct: number; sharePct: number;
  jth: number; temp: number; power: number; tempCls: string; online: boolean; badges: string[];
}

/** Fleet banner for the Swarm page: big animated total, share-of-fleet bar and a race lane per miner. */
@Component({
  selector: 'app-swarm-hero',
  templateUrl: './swarm-hero.component.html',
  styleUrls: ['./swarm-hero.component.scss'],
  standalone: true,
  imports: [CommonModule]
})
export class SwarmHeroComponent implements OnChanges, OnDestroy {
  @Input() swarm: any[] = [];

  public lanes: Lane[] = [];
  public totalGhs = 0;
  public shownText = '0';
  public shownUnit = 'GH/s';
  public online = 0;
  public offline = 0;
  public power = 0;
  public jth = 0;

  private shown = 0;
  private raf = 0;

  constructor(private cdr: ChangeDetectorRef) {}

  ngOnChanges(): void {
    const all = (this.swarm || []).filter(Boolean);
    this.offline = all.filter(d => !(d.hashRate > 0)).length;
    const devs = all.filter(d => d.hashRate > 0);
    this.totalGhs = devs.reduce((s, d) => s + (d.hashRate || 0), 0);
    this.power = devs.reduce((s, d) => s + (d.power || 0), 0);
    this.online = devs.filter(d => d.hashRate > 0).length;
    this.jth = this.totalGhs > 0 ? this.power / (this.totalGhs / 1000) : 0;
    const max = Math.max(1, ...devs.map(d => d.hashRate || 0));

    this.lanes = devs.map(d => {
      const ghs = d.hashRate || 0;
      const jth = ghs > 0 ? (d.power || 0) / (ghs / 1000) : 0;
      const temp = d.temp || 0;
      return {
        name: d.displayName || d.address || '?',
        model: `${d.deviceModel || 'Miner'}${d.asicCount > 1 ? ' · ' + d.asicCount + 'x ' : ' · '}${d.ASICModel || ''}`,
        color: d.swarmColor || '#22d3ee',
        ghs, widthPct: Math.max(ghs > 0 ? 4 : 0, (ghs / max) * 100),
        sharePct: this.totalGhs > 0 ? (ghs / this.totalGhs) * 100 : 0,
        jth, temp, power: d.power || 0,
        tempCls: temp >= 70 ? 'hot' : temp >= 60 ? 'warm' : 'cool',
        online: ghs > 0, badges: []
      };
    });

    if (devs.length > 1) {
      const eff = this.lanes.filter(l => l.online && l.jth > 0).sort((a, b) => a.jth - b.jth)[0];
      if (eff) { eff.badges.push('Most efficient'); }
      const bestIdx = devs.reduce((bi, d, i) => ((d.bestDiff || 0) > (devs[bi].bestDiff || 0) ? i : bi), 0);
      if ((devs[bestIdx].bestDiff || 0) > 0) { this.lanes[bestIdx].badges.push('Best share'); }
      const upIdx = devs.reduce((bi, d, i) => ((d.uptimeSeconds || 0) > (devs[bi].uptimeSeconds || 0) ? i : bi), 0);
      if ((devs[upIdx].uptimeSeconds || 0) > 0) { this.lanes[upIdx].badges.push('Longest uptime'); }
      const fast = this.lanes.reduce((bi, l, i) => (l.ghs > this.lanes[bi].ghs ? i : bi), 0);
      if (this.lanes[fast].ghs > 0) { this.lanes[fast].badges.push('Fastest'); }
    }
    this.animate();
  }

  ngOnDestroy(): void { cancelAnimationFrame(this.raf); }

  public get crossLabel(): string { return this.lanes.length > 1 ? `${this.lanes.length} miners, one swarm` : 'Your swarm'; }

  private format(ghs: number): void {
    if (ghs >= 1000) { this.shownText = (ghs / 1000).toFixed(2); this.shownUnit = 'TH/s'; }
    else { this.shownText = ghs.toFixed(1); this.shownUnit = 'GH/s'; }
  }

  private animate(): void {
    cancelAnimationFrame(this.raf);
    const reduce = typeof matchMedia === 'function' && matchMedia('(prefers-reduced-motion: reduce)').matches;
    if (reduce) { this.shown = this.totalGhs; this.format(this.shown); return; }
    const from = this.shown, to = this.totalGhs, t0 = performance.now(), dur = 900;
    const step = (t: number) => {
      const k = Math.min(1, (t - t0) / dur);
      this.shown = from + (to - from) * (1 - Math.pow(1 - k, 3));
      this.format(this.shown);
      this.cdr.markForCheck();
      if (k < 1) { this.raf = requestAnimationFrame(step); }
    };
    this.raf = requestAnimationFrame(step);
  }
}
