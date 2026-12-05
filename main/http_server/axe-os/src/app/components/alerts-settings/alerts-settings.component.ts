import { CommonModule } from '@angular/common';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Component, OnInit } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';

import { environment } from '../../../environments/environment';

interface AlertsInfo {
  enabled: boolean;
  hasUrl: boolean;
  urlHost: string;
  mode: number;
  quietEnabled: boolean;
  quietStart: number;
  quietEnd: number;
  digestEnabled: boolean;
  digestMinute: number;
  weeklyEnabled?: boolean;
  timezone: string;
  everSent: boolean;
  lastStatus: number;
  lastSecondsAgo: number;
}

@Component({
  selector: 'app-alerts-settings',
  templateUrl: './alerts-settings.component.html',
  standalone: true,
  imports: [CommonModule, FormsModule]
})
export class AlertsSettingsComponent implements OnInit {
  public info?: AlertsInfo;
  public loading = true;
  public busy = false;

  public enabled = false;
  public url = '';
  public clearUrl = false;
  public mode = 1;
  public quietEnabled = false;
  public quietStart = '23:00';
  public quietEnd = '07:00';
  public digestEnabled = false;
  public digestTime = '08:00';
  public weeklyEnabled = false;
  public timezone = 'GMT0BST,M3.5.0/1,M10.5.0/10';

  public readonly zones = [
    { value: 'GMT0BST,M3.5.0/1,M10.5.0/10', label: 'UK, Ireland, Portugal' },
    { value: 'CET-1CEST,M3.5.0,M10.5.0/3', label: 'Central Europe' },
    { value: 'EET-2EEST,M3.5.0/3,M10.5.0/4', label: 'Eastern Europe' },
    { value: 'EST5EDT,M3.2.0,M11.1.0', label: 'US Eastern' },
    { value: 'CST6CDT,M3.2.0,M11.1.0', label: 'US Central' },
    { value: 'MST7MDT,M3.2.0,M11.1.0', label: 'US Mountain' },
    { value: 'PST8PDT,M3.2.0,M11.1.0', label: 'US Pacific' },
    { value: 'AEST-10AEDT,M10.1.0,M4.1.0/3', label: 'Sydney, Melbourne' },
    { value: 'UTC0', label: 'UTC (no daylight saving)' }
  ];

  constructor(private http: HttpClient, private toastr: ToastrService) {}

  ngOnInit(): void {
    this.load();
  }

  private toTime(minutes: number): string {
    const h = Math.floor(minutes / 60).toString().padStart(2, '0');
    const m = (minutes % 60).toString().padStart(2, '0');
    return `${h}:${m}`;
  }

  private toMinutes(t: string): number {
    const [h, m] = t.split(':').map(Number);
    return (h || 0) * 60 + (m || 0);
  }

  private load(): void {
    if (environment.mock) {
      this.loading = false;
      return;
    }
    this.http.get<AlertsInfo>('/api/alerts').subscribe({
      next: info => {
        this.info = info;
        this.enabled = info.enabled;
        this.mode = info.mode;
        this.quietEnabled = info.quietEnabled;
        this.quietStart = this.toTime(info.quietStart);
        this.quietEnd = this.toTime(info.quietEnd);
        this.digestEnabled = !!info.digestEnabled;
        this.weeklyEnabled = !!info.weeklyEnabled;
        this.digestTime = this.toTime(info.digestMinute ?? 480);
        this.timezone = info.timezone;
        this.url = '';
        this.clearUrl = false;
        this.loading = false;
      },
      error: () => {
        this.loading = false;
        this.toastr.error('Could not read the alert settings');
      }
    });
  }

  private fail(err: HttpErrorResponse, fallback: string): void {
    this.busy = false;
    const message = err.error && typeof err.error === 'object' ? err.error.message : undefined;
    if (err.status !== 401 || !(err.error && err.error.otpRequired)) {
      this.toastr.error(message || fallback);
    }
  }

  public save(): void {
    if (this.busy) {
      return;
    }
    const body: Record<string, unknown> = {
      enabled: this.enabled,
      mode: Number(this.mode),
      quietEnabled: this.quietEnabled,
      quietStart: this.toMinutes(this.quietStart),
      quietEnd: this.toMinutes(this.quietEnd),
      digestEnabled: this.digestEnabled,
      digestMinute: this.toMinutes(this.digestTime),
      weeklyEnabled: this.weeklyEnabled,
      timezone: this.timezone
    };
    if (this.clearUrl) {
      body['url'] = '-';
    } else if (this.url.trim()) {
      body['url'] = this.url.trim();
    }
    this.busy = true;
    this.http.patch('/api/alerts', body).subscribe({
      next: () => {
        this.busy = false;
        this.toastr.success('Alert settings saved');
        this.load();
      },
      error: (err: HttpErrorResponse) => this.fail(err, 'Could not save the alert settings')
    });
  }

  public test(): void {
    if (this.busy) {
      return;
    }
    this.busy = true;
    this.http.post<{ ok: boolean; status: number }>('/api/alerts/test', {}).subscribe({
      next: res => {
        this.busy = false;
        if (res.ok) {
          this.toastr.success('Test alert sent. Check your chat.');
        } else if (res.status === 0) {
          this.toastr.error('Could not reach the web address. Save it first, and check the miner has internet.');
        } else {
          this.toastr.error(`The web address answered with error ${res.status}`);
        }
        this.load();
      },
      error: (err: HttpErrorResponse) => this.fail(err, 'Could not send the test alert')
    });
  }
}
