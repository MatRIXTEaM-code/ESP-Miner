import { CommonModule } from '@angular/common';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Component, OnInit } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';

import { environment } from '../../../environments/environment';
import { TooltipDirective } from '../../directives/tooltip.directive';

interface AutomationInfo {
  hangEnabled: boolean;
  hangMinutes: number;
  ecoEnabled: boolean;
  ecoStart: number;
  ecoEnd: number;
  ecoFrequency: number;
  ecoVoltage: number;
  ecoActive: boolean;
  govEnabled: boolean;
  govTemp: number;
  govActive: boolean;
  capEnabled: boolean;
  capWatts: number;
  clockValid: boolean;
}

@Component({
  selector: 'app-automation-settings',
  templateUrl: './automation-settings.component.html',
  standalone: true,
  imports: [CommonModule, FormsModule, TooltipDirective]
})
export class AutomationSettingsComponent implements OnInit {
  public info?: AutomationInfo;
  public loading = true;
  public busy = false;

  public hangEnabled = false;
  public hangMinutes = 15;
  public ecoEnabled = false;
  public ecoStart = '23:00';
  public ecoEnd = '07:00';
  public ecoFrequency = 0;
  public ecoVoltage = 0;
  public govEnabled = false;
  public govTemp = 65;
  public capEnabled = false;
  public capWatts = 0;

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
    this.http.get<AutomationInfo>('/api/automation').subscribe({
      next: info => {
        this.info = info;
        this.hangEnabled = info.hangEnabled;
        this.hangMinutes = info.hangMinutes;
        this.ecoEnabled = info.ecoEnabled;
        this.ecoStart = this.toTime(info.ecoStart);
        this.ecoEnd = this.toTime(info.ecoEnd);
        this.ecoFrequency = info.ecoFrequency;
        this.ecoVoltage = info.ecoVoltage;
        this.govEnabled = info.govEnabled;
        this.govTemp = info.govTemp;
        this.capEnabled = info.capEnabled;
        this.capWatts = info.capWatts;
        this.loading = false;
      },
      error: () => {
        this.loading = false;
        this.toastr.error('Could not read the automation settings');
      }
    });
  }

  public save(): void {
    if (this.busy) {
      return;
    }
    const body = {
      hangEnabled: this.hangEnabled,
      hangMinutes: Number(this.hangMinutes),
      ecoEnabled: this.ecoEnabled,
      ecoStart: this.toMinutes(this.ecoStart),
      ecoEnd: this.toMinutes(this.ecoEnd),
      ecoFrequency: Number(this.ecoFrequency) || 0,
      ecoVoltage: Number(this.ecoVoltage) || 0,
      govEnabled: this.govEnabled,
      govTemp: Number(this.govTemp),
      capEnabled: this.capEnabled,
      capWatts: Number(this.capWatts) || 0
    };
    this.busy = true;
    this.http.patch('/api/automation', body).subscribe({
      next: () => {
        this.busy = false;
        this.toastr.success('Automation settings saved');
        this.load();
      },
      error: (err: HttpErrorResponse) => {
        this.busy = false;
        const message = err.error && typeof err.error === 'object' ? err.error.message : undefined;
        if (err.status !== 401 || !(err.error && err.error.otpRequired)) {
          this.toastr.error(message || 'Could not save the automation settings');
        }
      }
    });
  }
}
