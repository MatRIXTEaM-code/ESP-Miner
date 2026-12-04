import { CommonModule } from '@angular/common';
import { Component, OnInit } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { HttpErrorResponse } from '@angular/common/http';
import { ToastrService } from 'ngx-toastr';
import * as QRCode from 'qrcode';

import { OtpEnrollment, OtpStatus } from '../../generated/models';
import { OtpService } from '../../services/otp.service';

type View = 'loading' | 'off' | 'enrolling' | 'on';

@Component({
  selector: 'app-otp-settings',
  templateUrl: './otp-settings.component.html',
  standalone: true,
  imports: [CommonModule, FormsModule]
})
export class OtpSettingsComponent implements OnInit {
  public view: View = 'loading';
  public status?: OtpStatus;
  public enrollment?: OtpEnrollment;
  public qrDataUrl = '';
  public code = '';
  public busy = false;

  constructor(private otp: OtpService, private toastr: ToastrService) {}

  ngOnInit(): void {
    this.refresh();
  }

  private refresh(): void {
    this.otp.getStatus().subscribe({
      next: status => {
        this.status = status;
        this.view = status.enabled ? 'on' : 'off';
      },
      error: () => {
        this.view = 'off';
        this.toastr.error('Could not read the OTP status');
      }
    });
  }

  public startEnrollment(): void {
    this.busy = true;
    this.otp.startEnrollment().subscribe({
      next: async enrollment => {
        this.enrollment = enrollment;
        this.qrDataUrl = await QRCode.toDataURL(enrollment.uri, { margin: 2, width: 220, errorCorrectionLevel: 'M' });
        this.code = '';
        this.view = 'enrolling';
        this.busy = false;
      },
      error: err => this.fail(err, 'Could not start enrollment')
    });
  }

  public cancelEnrollment(): void {
    this.enrollment = undefined;
    this.qrDataUrl = '';
    this.code = '';
    this.view = 'off';
  }

  public confirmEnrollment(): void {
    const code = this.cleanCode();
    if (!code) {
      return;
    }
    this.busy = true;
    this.otp.enable(code).subscribe({
      next: () => {
        this.toastr.success('OTP login enabled');
        this.enrollment = undefined;
        this.qrDataUrl = '';
        this.code = '';
        this.busy = false;
        this.refresh();
      },
      error: err => this.fail(err, 'Could not enable OTP')
    });
  }

  public disable(): void {
    const code = this.cleanCode();
    if (!code) {
      return;
    }
    this.busy = true;
    this.otp.disable(code).subscribe({
      next: () => {
        this.toastr.success('OTP login disabled');
        this.code = '';
        this.busy = false;
        this.refresh();
      },
      error: err => this.fail(err, 'Could not disable OTP')
    });
  }

  private cleanCode(): string | null {
    const code = this.code.replace(/\s+/g, '');
    if (code.length !== 6) {
      this.toastr.warning('Enter the 6 digit code from your authenticator app');
      return null;
    }
    return code;
  }

  private fail(err: unknown, fallback: string): void {
    this.busy = false;
    this.code = '';
    const status = err instanceof HttpErrorResponse ? err.status : undefined;
    if (status === 401) {
      this.toastr.error('That code is not valid');
    } else if (status === 429) {
      this.toastr.error('Too many failed attempts. Try again in 5 minutes.');
    } else if (status === 503) {
      this.toastr.error('The miner clock is not synced yet. Try again in a minute.');
    } else {
      this.toastr.error(fallback);
    }
  }
}
