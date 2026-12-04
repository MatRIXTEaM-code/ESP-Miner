import { Injectable, Optional } from '@angular/core';
import { BehaviorSubject, Observable, ReplaySubject, delay, from, map, of, take, tap } from 'rxjs';

import { Api } from '../generated/api';
import * as functions from '../generated/functions';
import { OtpEnrollment, OtpStatus } from '../generated/models';
import { environment } from '../../environments/environment';

const STORAGE_KEY = 'otpSession';

interface StoredSession {
  token: string;
  /** Browser clock expiry (ms). The device clock is not trusted for this. */
  expiresAt: number;
}

/**
 * Client side of the TOTP login: keeps the session token, and lets the HTTP
 * interceptor ask the user for a code when the device answers "OTP required".
 */
@Injectable({
  providedIn: 'root'
})
export class OtpService {
  /** true while the login dialog should be shown */
  private promptVisibleSubject = new BehaviorSubject<boolean>(false);
  public promptVisible$ = this.promptVisibleSubject.asObservable();

  private pendingLogin?: ReplaySubject<boolean>;

  constructor(@Optional() private api: Api) {}

  // ---- session token ------------------------------------------------------

  public get token(): string | null {
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      if (!raw) {
        return null;
      }
      const session = JSON.parse(raw) as StoredSession;
      if (!session.token || session.expiresAt <= Date.now()) {
        localStorage.removeItem(STORAGE_KEY);
        return null;
      }
      return session.token;
    } catch {
      return null;
    }
  }

  private storeToken(token: string, ttlSeconds: number): void {
    try {
      const session: StoredSession = { token, expiresAt: Date.now() + ttlSeconds * 1000 };
      localStorage.setItem(STORAGE_KEY, JSON.stringify(session));
    } catch {
      // storage unavailable: the user will simply be asked again
    }
  }

  public clearSession(): void {
    try {
      localStorage.removeItem(STORAGE_KEY);
    } catch {
      // ignore
    }
  }

  // ---- API ----------------------------------------------------------------

  public getStatus(): Observable<OtpStatus> {
    if (environment.mock || !this.api) {
      return of({ enabled: false, clockSynced: true }).pipe(delay(300));
    }
    return from(this.api.invoke(functions.getOtpStatus, {}));
  }

  public startEnrollment(): Observable<OtpEnrollment> {
    if (environment.mock || !this.api) {
      return of({
        secret: 'JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP',
        uri: 'otpauth://totp/Bitaxe:mock?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Bitaxe'
      }).pipe(delay(300));
    }
    return from(this.api.invoke(functions.startOtpEnrollment, {}));
  }

  /** Finish enrollment with a code from the new secret. */
  public enable(code: string): Observable<OtpStatus> {
    if (environment.mock || !this.api) {
      return of({ enabled: true, clockSynced: true }).pipe(delay(300));
    }
    return from(this.api.invoke(functions.updateOtp, { 'X-TOTP': code, body: { enabled: true } })).pipe(
      // the enrolling browser is the owner: log it in right away
      tap(() => this.clearSession())
    );
  }

  /** Turn OTP off. Needs a current code. */
  public disable(code: string): Observable<OtpStatus> {
    if (environment.mock || !this.api) {
      return of({ enabled: false, clockSynced: true }).pipe(delay(300));
    }
    return from(this.api.invoke(functions.updateOtp, { 'X-TOTP': code, body: { enabled: false } })).pipe(
      tap(() => this.clearSession())
    );
  }

  /** Exchange a code for a session token and remember it. */
  public login(code: string): Observable<void> {
    if (environment.mock || !this.api) {
      return of(void 0).pipe(delay(300));
    }
    return from(this.api.invoke(functions.createOtpSession, { 'X-TOTP': code })).pipe(
      tap(session => this.storeToken(session.token, session.ttlSeconds)),
      map(() => void 0)
    );
  }

  // ---- login prompt (used by the interceptor and the dialog) --------------

  /** Ask the user for a code. Emits true once logged in, false if cancelled. */
  public requestLogin(): Observable<boolean> {
    if (!this.pendingLogin) {
      const result = new ReplaySubject<boolean>(1);
      this.pendingLogin = result;
      this.promptVisibleSubject.next(true);
      result.pipe(take(1)).subscribe(() => {
        this.pendingLogin = undefined;
        this.promptVisibleSubject.next(false);
      });
    }
    return this.pendingLogin.asObservable().pipe(take(1));
  }

  public completeLogin(success: boolean): void {
    this.pendingLogin?.next(success);
  }
}
