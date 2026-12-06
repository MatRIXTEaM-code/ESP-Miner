import { DiagService } from './diag.service';

describe('DiagService', () => {
  const svc = new DiagService(null as never);

  const base: Record<string, unknown> = {
    version: 'abc', axeOSVersion: 'abc', idfVersion: '6', ASICModel: 'BM1370', boardVersion: '601', runningPartition: 'ota_0',
    uptimeSeconds: 7200, totalUptimeSeconds: 7200, resetReason: 'Software reset via esp_restart', useCustomWWW: false, overclockEnabled: 0, miningPaused: false,
    freeHeap: 100000, freeHeapInternal: 80000, minFreeHeap: 60000, maxAllocHeap: 50000, cpuUsage: 20,
    ssid: 'x', ipv4: '1.2.3.4', wifiRSSI: -55, wifiStatus: 'Connected!', hostname: 'h', apEnabled: 0,
    frequency: 525, actualFrequency: 525, coreVoltage: 1150, coreVoltageActual: 1148, hashRate_1m: 1080, hashRate_10m: 1080, hashRate_1h: 1080, expectedHashrate: 1100,
    power: 17, maxPower: 25, voltage: 5000, current: 3400, temp: 46, temp2: 0, vrTemp: 53, temptarget: 60, fanspeed: 40, fanrpm: 3000, autofanspeed: 1,
    sharesAccepted: 1000, sharesRejected: 2, errorPercentage: 0.4, bestDiff: 1, bestSessionDiff: 1, nominalVoltage: 5,
    poolConnectionInfo: 'Connected', isUsingFallbackStratum: 0, responseTime: 50, poolDifficulty: 1000,
    stratumURL: 'pool.example', stratumPort: 3333, stratumTLS: 0, stratumUser: 'bc1qexampleexampleexampleexample.worker', pools: [{ stratumUser: 'bc1qexampleexampleexampleexample.worker', stratumPassword: '*****' }],
  };
  const run = (over: Record<string, unknown> = {}) => DiagService.analyse({ ...base, ...over } as never, null, [], svc);

  it('a healthy miner has no problems or checks', () => {
    const r = run();
    expect(r.findings.filter(f => f.level !== 'ok').length).toBe(0);
  });

  it('flags a fan that does not turn', () => {
    const r = run({ fanrpm: 0, fanspeed: 60 });
    expect(r.findings.some(f => f.level === 'bad' && f.area === 'Fan')).toBeTrue();
  });

  it('flags weak Wi-Fi and high temperature', () => {
    const r = run({ wifiRSSI: -82, temp: 71 });
    expect(r.findings.some(f => f.area === 'Wi-Fi' && f.level === 'bad')).toBeTrue();
    expect(r.findings.some(f => f.area === 'Temperature' && f.level === 'bad')).toBeTrue();
  });

  it('reports an unreachable miner', () => {
    const r = DiagService.analyse(null, null, null, svc);
    expect(r.findings[0].level).toBe('bad');
  });

  it('never puts passwords or full wallet names into the report', () => {
    const r = run();
    expect(r.report).not.toContain('*****');
    expect(r.report).not.toContain('exampleexampleexampleexample.worker');
    expect(r.report).not.toMatch(/stratumPassword/);
  });

  it('reports Discord status and flags a failed send without exposing the address', () => {
    const a = { enabled: true, hasUrl: true, urlHost: 'discord.com', mode: 1, quietEnabled: false, quietStart: 0, quietEnd: 0,
      digestEnabled: true, weeklyEnabled: false, digestMinute: 480, timezone: 'GMT0', everSent: true, lastStatus: 0, lastSecondsAgo: 30 };
    const r = DiagService.analyse({ ...base } as never, null, [], svc, [], a);
    expect(r.report).toContain('== Discord / alerts ==');
    expect(r.report).toContain('discord.com');
    expect(r.findings.some(f => f.area === 'Discord' && f.level === 'warn')).toBeTrue();
  });
});
