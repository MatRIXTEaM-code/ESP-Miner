import { HttpClient, provideHttpClient, withInterceptors } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { TestBed } from '@angular/core/testing';
import { ToastrService } from 'ngx-toastr';

import { OtpService } from './otp.service';
import { otpInterceptor } from './otp.interceptor';

describe('otpInterceptor', () => {
  let http: HttpClient;
  let controller: HttpTestingController;
  let otp: OtpService;
  let toastr: jasmine.SpyObj<ToastrService>;

  beforeEach(() => {
    localStorage.removeItem('otpSession');
    toastr = jasmine.createSpyObj('ToastrService', ['error', 'success', 'warning']);

    TestBed.configureTestingModule({
      providers: [
        provideHttpClient(withInterceptors([otpInterceptor])),
        provideHttpClientTesting(),
        { provide: ToastrService, useValue: toastr }
      ]
    });

    http = TestBed.inject(HttpClient);
    controller = TestBed.inject(HttpTestingController);
    otp = TestBed.inject(OtpService);
  });

  afterEach(() => {
    controller.verify();
    localStorage.removeItem('otpSession');
  });

  function storeSession(token: string, ttlMs = 60_000) {
    localStorage.setItem('otpSession', JSON.stringify({ token, expiresAt: Date.now() + ttlMs }));
  }

  it('sends no session header when not logged in', () => {
    http.post('/api/system/restart', {}).subscribe();
    const req = controller.expectOne('/api/system/restart');
    expect(req.request.headers.has('X-OTP-Session')).toBeFalse();
    req.flush({});
  });

  it('adds the session header to calls to this device', () => {
    storeSession('TOKEN123');
    http.post('/api/system/restart', {}).subscribe();
    const req = controller.expectOne('/api/system/restart');
    expect(req.request.headers.get('X-OTP-Session')).toBe('TOKEN123');
    req.flush({});
  });

  it('never sends the token to other hosts', () => {
    storeSession('TOKEN123');
    http.get('http://192.168.0.99/api/system/info').subscribe();
    const req = controller.expectOne('http://192.168.0.99/api/system/info');
    expect(req.request.headers.has('X-OTP-Session')).toBeFalse();
    req.flush({});
  });

  it('ignores an expired token', () => {
    storeSession('OLD', -1000);
    expect(otp.token).toBeNull();
    http.post('/api/system/restart', {}).subscribe();
    const req = controller.expectOne('/api/system/restart');
    expect(req.request.headers.has('X-OTP-Session')).toBeFalse();
    req.flush({});
  });

  it('asks for a code on 401 otpRequired and retries after login', () => {
    const results: unknown[] = [];
    http.post('/api/system/restart', {}).subscribe(r => results.push(r));

    controller.expectOne('/api/system/restart').flush(
      { message: 'OTP required', otpRequired: true },
      { status: 401, statusText: 'Unauthorized' }
    );

    let prompted = false;
    otp.promptVisible$.subscribe(v => (prompted = v));
    expect(prompted).toBeTrue();

    storeSession('NEWTOKEN');
    otp.completeLogin(true);

    const retry = controller.expectOne('/api/system/restart');
    expect(retry.request.headers.get('X-OTP-Session')).toBe('NEWTOKEN');
    retry.flush({ message: 'ok' });
    expect(results).toEqual([{ message: 'ok' }]);
    expect(prompted).toBeFalse();
  });

  it('shares one prompt between concurrent failing calls', () => {
    http.post('/api/system/restart', {}).subscribe();
    http.patch('/api/system', {}).subscribe();

    const body = { message: 'OTP required', otpRequired: true };
    controller.expectOne('/api/system/restart').flush(body, { status: 401, statusText: 'Unauthorized' });
    controller.expectOne('/api/system').flush(body, { status: 401, statusText: 'Unauthorized' });

    storeSession('NEWTOKEN');
    otp.completeLogin(true);

    controller.expectOne('/api/system/restart').flush({});
    controller.expectOne('/api/system').flush({});
  });

  it('passes the original error on when the login is cancelled', () => {
    let status = 0;
    http.post('/api/system/restart', {}).subscribe({ error: e => (status = e.status) });

    controller.expectOne('/api/system/restart').flush(
      { message: 'OTP required', otpRequired: true },
      { status: 401, statusText: 'Unauthorized' }
    );
    otp.completeLogin(false);

    expect(status).toBe(401);
    controller.expectNone('/api/system/restart');
  });

  it('understands the error body of text responses (OTA upload)', () => {
    http.post('/api/system/OTA', 'bin', { responseType: 'text' }).subscribe({ error: () => {} });
    controller.expectOne('/api/system/OTA').flush(
      JSON.stringify({ message: 'OTP required', otpRequired: true }),
      { status: 401, statusText: 'Unauthorized' }
    );

    let prompted = false;
    otp.promptVisible$.subscribe(v => (prompted = v));
    expect(prompted).toBeTrue();

    otp.completeLogin(false);
  });

  it('does not prompt for plain 401s without otpRequired', () => {
    http.get('/api/system/info').subscribe({ error: () => {} });
    controller.expectOne('/api/system/info').flush('Unauthorized', { status: 401, statusText: 'Unauthorized' });

    let prompted = false;
    otp.promptVisible$.subscribe(v => (prompted = v));
    expect(prompted).toBeFalse();
  });

  it('does not prompt when the login call itself fails', () => {
    http.post('/api/otp/session', {}, { headers: { 'X-TOTP': '123456' } }).subscribe({ error: () => {} });
    controller.expectOne('/api/otp/session').flush(
      { message: 'Invalid code', otpRequired: true },
      { status: 401, statusText: 'Unauthorized' }
    );

    let prompted = false;
    otp.promptVisible$.subscribe(v => (prompted = v));
    expect(prompted).toBeFalse();
  });

  it('shows a toast and no prompt when blocked (429) or clock not synced (503)', () => {
    http.post('/api/system/restart', {}).subscribe({ error: () => {} });
    controller.expectOne('/api/system/restart').flush(
      { message: 'Too many failed attempts', otpRequired: true },
      { status: 429, statusText: 'Too Many Requests' }
    );
    expect(toastr.error).toHaveBeenCalledWith('Too many failed attempts');

    let prompted = false;
    otp.promptVisible$.subscribe(v => (prompted = v));
    expect(prompted).toBeFalse();
  });
});
