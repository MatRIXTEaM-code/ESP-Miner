import { Component, OnInit, OnDestroy } from '@angular/core';
import { Observable, Subject, combineLatest, shareReplay, first, takeUntil, map } from 'rxjs';
import { HttpErrorResponse } from '@angular/common/http';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { ToastrService } from 'ngx-toastr';
import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { LoadingService } from 'src/app/services/loading.service';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { ByteSuffixPipe } from 'src/app/pipes/byte-suffix.pipe';
import { SystemInfo as ISystemInfo, SystemAsic as ISystemASIC, GenericResponse, } from 'src/app/generated/models';
import { formatNumber } from '@angular/common';

type TableRow = {
  label: string;
  value: string;
  class?: string;
  valueClass?: string;
  color?: string;
  isSensitiveData?: boolean;
  tooltip?: string;
}

export type Ring = { label: string; pct: number; text: string; sub: string; cls: string };
export type Hero = {
  model: string; asic: string; board: string; version: string; idf: string; uptime: string; totalUptime: string;
  hashes: string; work: string; reset: string; rings: Ring[]; heapTotal: string; heapInternal: string; heapMin: string; heapMax: string;
  heapPct: number; heapMinPct: number; color: string; ip: string; ssid: string; rssi: number;
};

type CombinedData = {
  info: ISystemInfo,
  asic: ISystemASIC
};

@Component({
    selector: 'app-system',
    templateUrl: './system.component.html',
    styleUrls: ['./system.component.scss'],
    standalone: false
})
export class SystemComponent implements OnInit, OnDestroy {
  public systemRows$: Observable<TableRow[]>;
  public hero$: Observable<Hero>;
  public showAll = false;
  public readonly C = 2 * Math.PI * 40;
  public isConnected$: Observable<boolean>;

  private destroy$ = new Subject<void>();

  constructor(
    private systemService: SystemApiService,
    private liveDataService: LiveDataService,
    private loadingService: LoadingService,
    private toastr: ToastrService,
  ) {
    this.isConnected$ = this.liveDataService.connected$;
    
    const info$ = this.liveDataService.info$;
    const asic$ = this.systemService.getAsicSettings().pipe(
      shareReplay({ refCount: true, bufferSize: 1 })
    );

    const combinedData$ = combineLatest([info$, asic$]).pipe(
      map(([info, asic]) => ({ info, asic }))
    );

    this.hero$ = combinedData$.pipe(map(data => this.getHero(data)));

    this.systemRows$ = combinedData$.pipe(
      map(data => this.getSystemRows(data))
    );
  }

  ngOnInit() {
    this.systemRows$
      .pipe(first(), this.loadingService.lockUIUntilComplete(), takeUntil(this.destroy$))
      .subscribe();
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }

  public dash(pct: number): string { return `${Math.max(0, Math.min(100, pct)) / 100 * this.C} ${this.C}`; }

  getHero(d: CombinedData): Hero {
    const i: any = d.info;
    const cpu = Number(i.cpuUsage) || 0;
    const rssi = Number(i.wifiRSSI) || -100;
    const wifi = Math.max(0, Math.min(100, Math.round(((rssi + 90) / 40) * 100)));
    const power = Number(i.power) || 0, maxP = Number(i.maxPower) || 0;
    const powerPct = maxP > 0 ? (power / maxP) * 100 : 0;
    const fan = Number(i.fanspeed) || 0;
    const heap = Number(i.freeHeap) || 0, minHeap = Number(i.minFreeHeap) || 0, maxBlock = Number(i.maxAllocHeap) || 0;
    return {
      model: d.asic.deviceModel || 'Other', asic: (d.asic.asicCount > 1 ? d.asic.asicCount + 'x ' : '') + d.asic.ASICModel,
      board: i.boardVersion, version: i.version, idf: i.idfVersion,
      uptime: DateAgoPipe.transform(i.uptimeSeconds), totalUptime: DateAgoPipe.transform(i.totalUptimeSeconds || 0),
      hashes: formatNumber(i.totalHashes || 0, 'en-us'), work: (i.totalLog2Work || 0).toFixed(2), reset: i.resetReason,
      color: d.asic.swarmColor || 'var(--color-primary)', ip: i.ipv4, ssid: i.ssid, rssi,
      heapTotal: ByteSuffixPipe.transform(heap), heapInternal: ByteSuffixPipe.transform(i.freeHeapInternal),
      heapMin: ByteSuffixPipe.transform(minHeap), heapMax: ByteSuffixPipe.transform(maxBlock),
      heapPct: heap > 0 ? Math.min(100, (minHeap / heap) * 100) : 0, heapMinPct: heap > 0 ? Math.min(100, (maxBlock / heap) * 100) : 0,
      rings: [
        { label: 'CPU', pct: cpu, text: cpu.toFixed(0) + '%', sub: 'usage', cls: cpu > 85 ? 'bad' : cpu > 65 ? 'ok' : 'good' },
        { label: 'Wi-Fi', pct: wifi, text: wifi + '%', sub: rssi + ' dBm', cls: wifi < 40 ? 'bad' : wifi < 60 ? 'ok' : 'good' },
        { label: 'Power', pct: powerPct, text: power.toFixed(1) + ' W', sub: maxP > 0 ? 'of ' + maxP.toFixed(0) + ' W limit' : 'draw', cls: powerPct > 90 ? 'bad' : powerPct > 75 ? 'ok' : 'good' },
        { label: 'Fan', pct: fan, text: fan.toFixed(0) + '%', sub: (i.fanrpm || 0) + ' rpm', cls: fan > 95 ? 'ok' : 'good' }
      ]
    };
  }

  trackByRowLabel(index: number, row: TableRow): string {
    return row.label;
  }

  getWifiRssiColor(rssi: number): string {
    if (rssi > -50) return 'text-green-500';
    if (rssi <= -50 && rssi > -60) return 'text-blue-500';
    if (rssi <= -60 && rssi > -70) return 'text-orange-500';

    return 'text-red-500';
  }

  getWifiRssiTooltip(rssi: number): string {
    if (rssi > -50) return 'Excellent';
    if (rssi <= -50 && rssi > -60) return 'Good';
    if (rssi <= -60 && rssi > -70) return 'Fair';

    return 'Weak';
  }

  getSystemRows(data: CombinedData): TableRow[] {
    const rows: TableRow[] = [
      { label: 'Device Model', value: data.asic.deviceModel || 'Other', color: data.asic.swarmColor || 'gray' },
      { label: 'Board Version', value: data.info.boardVersion },
      { label: 'ASIC Type', value: (data.asic.asicCount > 1 ? data.asic.asicCount + 'x ' : ' ') + data.asic.ASICModel, class: 'pb-6' },
      { label: 'Uptime', value: DateAgoPipe.transform(data.info.uptimeSeconds) },
      { label: 'Total Uptime', value: DateAgoPipe.transform(data.info.totalUptimeSeconds || 0) },
      { label: 'Total Log2 Work', value: (data.info.totalLog2Work || 0).toFixed(6) },
      { label: 'Total Hashes', value: formatNumber(data.info.totalHashes || 0, 'en-us')},
      { label: 'Reset Reason', value: data.info.resetReason, class: 'pb-6' },
      { label: 'Wi-Fi SSID', value: data.info.ssid, isSensitiveData: true },
      { label: 'Wi-Fi Status', value: data.info.wifiStatus },
      { label: 'Wi-Fi RSSI', value: data.info.wifiRSSI + ' dBm', valueClass: this.getWifiRssiColor(data.info.wifiRSSI), tooltip: this.getWifiRssiTooltip(data.info.wifiRSSI) },
      { label: 'Wi-Fi IPv4', value: data.info.ipv4},
      { label: 'Wi-Fi IPv6', value: data.info.ipv6, class: 'pb-6', isSensitiveData: true},
      { label: 'MAC Address', value: data.info.macAddr, class: 'pb-6', isSensitiveData: true },
      { label: 'CPU Usage', value: data.info.cpuUsage.toFixed(1) + '%'},
      { label: 'Free Heap Memory', value: ByteSuffixPipe.transform(data.info.freeHeap)},
      { label: '• Internal', value: ByteSuffixPipe.transform(data.info.freeHeapInternal)},
      { label: '• Spiram', value: ByteSuffixPipe.transform(data.info.freeHeapSpiram) },
      { label: '• Min Free (All Time)', value: ByteSuffixPipe.transform(data.info.minFreeHeap)},
      { label: '• Max Alloc Block', value: ByteSuffixPipe.transform(data.info.maxAllocHeap), class: 'pb-6' },
      { label: 'Firmware Version', value: data.info.version },
    ];

    if (data.info.useCustomWWW === 1) {
      rows.push({ label: 'AxeOS Version', value: data.info.axeOSVersion });
    }

    rows.push({ label: 'ESP-IDF Version', value: data.info.idfVersion });

    return rows;
  }

  identifyDevice(): void {
    this.systemService.identify()
      .pipe(this.loadingService.lockUIUntilComplete())
      .subscribe({
        next: (result) => {
          this.toastr.success((result as GenericResponse).message);
        },
        error: (err: HttpErrorResponse) => {
          this.toastr.error(`Could not identify device. ${getHttpErrorMessage(err)}`);
        }
      });
  }
}
