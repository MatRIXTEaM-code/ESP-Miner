import { Component } from '@angular/core';
import { takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { HttpErrorResponse } from '@angular/common/http';

import { OtpService } from '../../services/otp.service';

@Component({
  selector: 'app-otp-login',
  templateUrl: './otp-login.component.html',
  standalone: false
})
export class OtpLoginComponent {
  public visible = false;
  public code = '';
  public error = '';
  public busy = false;

  constructor(private otp: OtpService) {
    this.otp.promptVisible$.pipe(takeUntilDestroyed()).subscribe(visible => {
      this.visible = visible;
      if (visible) {
        this.code = '';
        this.error = '';
        this.busy = false;
      }
    });
  }

  public submit(): void {
    const code = this.code.replace(/\s+/g, '');
    if (this.busy || code.length !== 6) {
      return;
    }

    this.busy = true;
    this.error = '';
    this.otp.login(code).subscribe({
      next: () => this.otp.completeLogin(true),
      error: (err: unknown) => {
        this.busy = false;
        this.code = '';
        this.error = describeLoginError(err);
      }
    });
  }

  public cancel(): void {
    this.otp.completeLogin(false);
  }
}

function describeLoginError(err: unknown): string {
  const status = err instanceof HttpErrorResponse ? err.status : (err as { status?: number })?.status;
  switch (status) {
    case 401: return 'That code is not valid. Wait for the next code and try again.';
    case 429: return 'Too many failed attempts. Try again in 5 minutes.';
    case 503: return 'The miner clock is not synced yet. Try again in a minute.';
    default: return 'Could not sign in. Check the connection to the miner.';
  }
}
