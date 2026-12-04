import { Component, ViewChild, AfterViewInit, OnInit, OnDestroy } from '@angular/core';
import { FormGroup } from '@angular/forms';
import { Observable, Subject, timer, switchMap, catchError, of, takeUntil } from 'rxjs';
import { NetworkEditComponent } from '../network-edit/network.edit.component';
import { SystemApiService } from 'src/app/services/system.service';

/** Kept outside the component so the signal history survives moving to another page and back. */
const RSSI_HISTORY: number[] = [];
const RSSI_MAX = 60; // 5 minutes at one sample per 5 s

export interface NetInfo {
  ssid: string; hostname: string; mdns: string; ipv4: string; ipv6: string; mac: string; status: string;
  rssi: number; quality: number; qualityText: string; uptime: number; poolMs: number; poolConn: string;
  fallback: boolean; ap: boolean; pool: string;
}

@Component({
    selector: 'app-network',
    templateUrl: './network.component.html',
    styleUrls: ['./network.component.scss'],
    standalone: false
})
export class NetworkComponent implements OnInit, AfterViewInit, OnDestroy {
  form$!: Observable<FormGroup | null>;
  public net: NetInfo | null = null;
  public offline = false;
  public sparkPoints = '';
  public sparkArea = '';
  public sparkMin = 0;
  public sparkMax = 0;
  public copied = '';
  public readonly C = 2 * Math.PI * 52; // gauge circumference

  private destroy$ = new Subject<void>();

  @ViewChild(NetworkEditComponent) networkEditComponent!: NetworkEditComponent;

  constructor(private systemService: SystemApiService) {}

  ngOnInit() {
    timer(0, 5000).pipe(
      switchMap(() => this.systemService.getInfo().pipe(catchError(() => of(null)))),
      takeUntil(this.destroy$)
    ).subscribe((i: any) => {
      if (!i) { this.offline = true; return; }
      this.offline = false;
      const rssi = Number(i.wifiRSSI);
      const quality = this.quality(rssi);
      this.net = {
        ssid: i.ssid, hostname: i.hostname, mdns: i.mdnsHostname || (i.hostname ? i.hostname + '.local' : ''),
        ipv4: i.ipv4, ipv6: i.ipv6, mac: i.macAddr, status: i.wifiStatus, rssi, quality,
        qualityText: quality >= 80 ? 'Excellent' : quality >= 60 ? 'Good' : quality >= 40 ? 'Fair' : 'Weak',
        uptime: Number(i.uptimeSeconds) || 0, poolMs: Number(i.responseTime) || 0, poolConn: i.poolConnectionInfo,
        fallback: !!i.isUsingFallbackStratum, ap: !!i.apEnabled, pool: i.stratumURL ? `${i.stratumURL}:${i.stratumPort}` : ''
      };
      if (isFinite(rssi) && rssi < 0) {
        RSSI_HISTORY.push(rssi);
        if (RSSI_HISTORY.length > RSSI_MAX) { RSSI_HISTORY.shift(); }
      }
      this.buildSpark();
    });
  }

  ngAfterViewInit() {
    this.form$ = this.networkEditComponent.form$;
  }

  ngOnDestroy() { this.destroy$.next(); this.destroy$.complete(); }

  /** dBm to a 0-100 quality: -50 or better is full, -90 or worse is empty. */
  public quality(rssi: number): number {
    if (!isFinite(rssi) || rssi >= 0) { return 0; }
    return Math.max(0, Math.min(100, Math.round(((rssi + 90) / 40) * 100)));
  }

  public get isConnected(): boolean { return !!this.net && /connected/i.test(this.net.status || ''); }

  public get bars(): number { return !this.net ? 0 : this.net.quality >= 80 ? 4 : this.net.quality >= 60 ? 3 : this.net.quality >= 40 ? 2 : this.net.quality > 0 ? 1 : 0; }

  public get tip(): string {
    const n = this.net;
    if (!n) { return ''; }
    if (!this.isConnected) { return 'The miner is not connected to Wi-Fi. Check the network name and password below, then press Save.'; }
    if (n.quality < 40) { return 'The signal is weak. Move the miner closer to the router, or add an access point, to avoid dropped shares.'; }
    if (n.quality < 60) { return 'The signal is fair. It should work, but a closer position gives steadier mining.'; }
    if (n.poolMs > 400) { return 'The pool is slow to answer. A pool closer to you can lower stale shares.'; }
    return 'Everything looks healthy. Wi-Fi is strong and the pool answers quickly.';
  }

  public get dash(): string { return `${(this.net?.quality ?? 0) / 100 * this.C} ${this.C}`; }

  public get latencyClass(): string { const m = this.net?.poolMs ?? 0; return m === 0 ? '' : m < 150 ? 'good' : m < 400 ? 'ok' : 'bad'; }

  public up(s: number): string {
    const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
    return d > 0 ? `${d}d ${h}h ${m}m` : h > 0 ? `${h}h ${m}m` : `${m}m ${Math.floor(s % 60)}s`;
  }

  public copy(text: string, key: string) {
    if (!text) { return; }
    try { navigator.clipboard?.writeText(text); this.copied = key; setTimeout(() => this.copied = '', 1500); } catch { /* clipboard may be blocked on plain http */ }
  }

  private buildSpark() {
    const v = RSSI_HISTORY;
    if (v.length < 2) { this.sparkPoints = ''; this.sparkArea = ''; return; }
    let min = Math.min(...v), max = Math.max(...v);
    if (max - min < 6) { min -= 3; max += 3; }
    this.sparkMin = Math.round(min); this.sparkMax = Math.round(max);
    const pts = v.map((y, i) => `${((i / (RSSI_MAX - 1)) * 300 + (300 - ((v.length - 1) / (RSSI_MAX - 1)) * 300)).toFixed(1)},${(66 - ((y - min) / (max - min)) * 58).toFixed(1)}`);
    this.sparkPoints = pts.join(' ');
    const first = pts[0].split(',')[0], last = pts[pts.length - 1].split(',')[0];
    this.sparkArea = `${first},70 ${pts.join(' ')} ${last},70`;
  }
}
