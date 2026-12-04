import { CommonModule } from '@angular/common';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Component } from '@angular/core';
import { ToastrService } from 'ngx-toastr';
import { firstValueFrom } from 'rxjs';

/**
 * Settings that can be backed up and restored. Secrets (Wi-Fi password, pool passwords, OTP secret,
 * alert web address, MQTT password) are never read back from the miner, so they are not in the file
 * and are never changed by a restore. Wi-Fi name and pools are left alone for the same reason.
 */
const KEYS: { key: string; label: string; type: 'number' | 'string' }[] = [
  { key: 'hostname', label: 'Host name', type: 'string' },
  { key: 'frequency', label: 'Frequency (MHz)', type: 'number' },
  { key: 'coreVoltage', label: 'Core voltage (mV)', type: 'number' },
  { key: 'overclockEnabled', label: 'Overclock enabled', type: 'number' },
  { key: 'autofanspeed', label: 'Automatic fan', type: 'number' },
  { key: 'manualFanSpeed', label: 'Manual fan speed (%)', type: 'number' },
  { key: 'minFanSpeed', label: 'Minimum fan speed (%)', type: 'number' },
  { key: 'temptarget', label: 'Target temperature (°C)', type: 'number' },
  { key: 'display', label: 'Display', type: 'string' },
  { key: 'rotation', label: 'Screen rotation', type: 'number' },
  { key: 'invertscreen', label: 'Invert screen', type: 'number' },
  { key: 'displayTimeout', label: 'Screen timeout', type: 'number' },
  { key: 'statsFrequency', label: 'Statistics interval', type: 'number' },
];

interface BackupFile {
  kind: 'bitaxe-settings-backup';
  version: 1;
  created: string;
  firmware?: string;
  settings: Record<string, string | number>;
}

interface Change { label: string; now: string | number | undefined; then: string | number; }

@Component({
  selector: 'app-backup-settings',
  templateUrl: './backup-settings.component.html',
  standalone: true,
  imports: [CommonModule]
})
export class BackupSettingsComponent {
  public busy = false;
  public pending?: { file: BackupFile; changes: Change[] };
  public message = '';

  constructor(private http: HttpClient, private toastr: ToastrService) {}

  private async current(): Promise<Record<string, any>> {
    return firstValueFrom(this.http.get<Record<string, any>>('/api/system/info'));
  }

  public async download(): Promise<void> {
    if (this.busy) { return; }
    this.busy = true;
    try {
      const info = await this.current();
      const settings: Record<string, string | number> = {};
      for (const k of KEYS) {
        const v = info[k.key];
        if (typeof v === k.type) { settings[k.key] = v; }
      }
      const file: BackupFile = {
        kind: 'bitaxe-settings-backup', version: 1, created: new Date().toISOString(),
        firmware: String(info['version'] || ''), settings
      };
      const host = String(info['hostname'] || 'miner').replace(/[^A-Za-z0-9_-]/g, '');
      const stamp = new Date().toISOString().slice(0, 10);
      const blob = new Blob([JSON.stringify(file, null, 2)], { type: 'application/json' });
      const a = document.createElement('a');
      a.href = URL.createObjectURL(blob);
      a.download = `${host}-settings-${stamp}.json`;
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(a.href), 2000);
      this.toastr.success('Backup downloaded');
    } catch {
      this.toastr.error('Could not read the settings from the miner');
    }
    this.busy = false;
  }

  public async chosen(ev: Event): Promise<void> {
    const input = ev.target as HTMLInputElement;
    const f = input.files && input.files[0];
    input.value = '';
    this.pending = undefined;
    this.message = '';
    if (!f) { return; }
    if (f.size > 20000) { this.message = 'That does not look like a settings backup (file too large).'; return; }
    try {
      const file = JSON.parse(await f.text()) as BackupFile;
      if (file.kind !== 'bitaxe-settings-backup' || file.version !== 1 || typeof file.settings !== 'object' || !file.settings) {
        this.message = 'That is not a settings backup made by this page.';
        return;
      }
      const now = await this.current();
      const changes: Change[] = [];
      const clean: Record<string, string | number> = {};
      for (const k of KEYS) {
        const v = file.settings[k.key];
        if (typeof v !== k.type) { continue; }
        clean[k.key] = v;
        if (now[k.key] !== v) { changes.push({ label: k.label, now: now[k.key], then: v }); }
      }
      file.settings = clean;
      if (!changes.length) {
        this.message = 'Nothing to restore: the miner already has these settings.';
        return;
      }
      this.pending = { file, changes };
    } catch {
      this.message = 'Could not read that file.';
    }
  }

  public cancel(): void {
    this.pending = undefined;
  }

  public async restore(): Promise<void> {
    if (!this.pending || this.busy) { return; }
    this.busy = true;
    try {
      await firstValueFrom(this.http.patch('/api/system', this.pending.file.settings));
      this.toastr.success('Settings restored');
      this.pending = undefined;
      this.message = 'Restored. Some settings only apply after the miner restarts.';
    } catch (e) {
      const err = e as HttpErrorResponse;
      if (!(err.status === 401 && err.error && err.error.otpRequired)) {
        this.toastr.error('Could not restore the settings');
      }
    }
    this.busy = false;
  }
}
