import { CommonModule } from '@angular/common';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Component, OnInit } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';

import { environment } from '../../../environments/environment';

interface MqttInfo {
  enabled: boolean;
  uri: string;
  user: string;
  hasPassword: boolean;
  topic: string;
  baseTopic: string;
  seconds: number;
  homeAssistant: boolean;
  allowControl: boolean;
  connected: boolean;
}

@Component({
  selector: 'app-mqtt-settings',
  templateUrl: './mqtt-settings.component.html',
  standalone: true,
  imports: [CommonModule, FormsModule]
})
export class MqttSettingsComponent implements OnInit {
  public info?: MqttInfo;
  public loading = true;
  public busy = false;

  // form fields
  public enabled = false;
  public uri = '';
  public user = '';
  public password = '';
  public clearPassword = false;
  public topic = '';
  public seconds = 30;
  public homeAssistant = true;
  public allowControl = false;

  constructor(private http: HttpClient, private toastr: ToastrService) {}

  ngOnInit(): void {
    this.load();
  }

  private load(): void {
    if (environment.mock) {
      this.loading = false;
      return;
    }
    this.http.get<MqttInfo>('/api/mqtt').subscribe({
      next: info => {
        this.info = info;
        this.enabled = info.enabled;
        this.uri = info.uri;
        this.user = info.user;
        this.topic = info.topic;
        this.seconds = info.seconds;
        this.homeAssistant = info.homeAssistant;
        this.allowControl = !!info.allowControl;
        this.password = '';
        this.clearPassword = false;
        this.loading = false;
      },
      error: () => {
        this.loading = false;
        this.toastr.error('Could not read the MQTT settings');
      }
    });
  }

  public save(): void {
    if (this.busy) {
      return;
    }
    const body: Record<string, unknown> = {
      uri: this.uri.trim(),
      user: this.user.trim(),
      topic: this.topic.trim(),
      seconds: Number(this.seconds),
      homeAssistant: this.homeAssistant,
      allowControl: this.allowControl,
      enabled: this.enabled
    };
    if (this.clearPassword) {
      body['password'] = '-';
    } else if (this.password) {
      body['password'] = this.password;
    }

    this.busy = true;
    this.http.patch('/api/mqtt', body).subscribe({
      next: () => {
        this.busy = false;
        this.toastr.success('MQTT settings saved');
        // give the miner a moment to connect before reading the state back
        setTimeout(() => this.load(), 4000);
        this.load();
      },
      error: (err: HttpErrorResponse) => {
        this.busy = false;
        const message = err.error && typeof err.error === 'object' ? err.error.message : undefined;
        if (err.status !== 401 || !(err.error && err.error.otpRequired)) {
          this.toastr.error(message || 'Could not save the MQTT settings');
        }
      }
    });
  }
}
