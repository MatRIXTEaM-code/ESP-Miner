import { HttpErrorResponse, HttpInterceptorFn, HttpRequest } from '@angular/common/http';
import { inject } from '@angular/core';
import { ToastrService } from 'ngx-toastr';
import { catchError, switchMap, throwError } from 'rxjs';

import { OtpService } from './otp.service';

/** Only calls to this device (relative /api/ URLs). Other miners in the swarm are never sent our token. */
function isDeviceApiCall(req: HttpRequest<unknown>): boolean {
  return req.url.startsWith('/api/') || req.url.startsWith('api/');
}

/** The login endpoint reports wrong codes itself; it must not trigger another prompt. */
function isLoginCall(req: HttpRequest<unknown>): boolean {
  return req.headers.has('X-TOTP');
}

function otpErrorBody(err: HttpErrorResponse): { message?: string; otpRequired?: boolean } | null {
  let body: unknown = err.error;
  if (typeof body === 'string') {
    try {
      body = JSON.parse(body);
    } catch {
      return null;
    }
  }
  if (body && typeof body === 'object') {
    return body as { message?: string; otpRequired?: boolean };
  }
  return null;
}

export const otpInterceptor: HttpInterceptorFn = (req, next) => {
  if (!isDeviceApiCall(req)) {
    return next(req);
  }

  const otp = inject(OtpService);
  const toastr = inject(ToastrService);

  const withSession = (r: HttpRequest<unknown>) => {
    const token = otp.token;
    return token && !r.headers.has('X-OTP-Session') ? r.clone({ setHeaders: { 'X-OTP-Session': token } }) : r;
  };

  return next(withSession(req)).pipe(
    catchError((err: unknown) => {
      if (!(err instanceof HttpErrorResponse)) {
        return throwError(() => err);
      }

      const body = otpErrorBody(err);
      if (!body?.otpRequired) {
        return throwError(() => err);
      }

      // blocked (429) or clock not synced (503): nothing the dialog can fix
      if (err.status === 429 || err.status === 503) {
        toastr.error(body.message ?? 'OTP is currently unavailable');
        return throwError(() => err);
      }

      if (err.status === 401 && !isLoginCall(req)) {
        otp.clearSession();
        return otp.requestLogin().pipe(
          switchMap(loggedIn => (loggedIn ? next(withSession(req)) : throwError(() => err)))
        );
      }

      return throwError(() => err);
    })
  );
};
