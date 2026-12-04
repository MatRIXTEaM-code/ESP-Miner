import { LabConfig, LabService, LabStart } from './lab.service';

describe('LabService.buildPlan', () => {
  const svc = new LabService(null as never, { run: (f: () => void) => f() } as never);
  const start: LabStart = { frequency: 525, coreVoltage: 1150, absMinCoreVoltage: 1000, absMinFrequency: 400 };
  const base: LabConfig = { mode: 'voltage', stepMv: 10, floorMv: 0, stepMhz: 25, floorMhz: 0, preset: 'quick', tempLimit: 66 };

  for (const mode of ['voltage', 'frequency', 'both', 'map', 'measure'] as const) {
    it(`never goes above the starting values or below the floors (${mode})`, () => {
      const plan = svc.buildPlan({ ...base, mode }, start);
      expect(plan.length).toBeGreaterThan(0);
      for (const p of plan) {
        expect(p.freq).toBeLessThanOrEqual(start.frequency);
        expect(p.volt).toBeLessThanOrEqual(start.coreVoltage);
        expect(p.freq).toBeGreaterThanOrEqual(start.absMinFrequency);
        expect(p.volt).toBeGreaterThanOrEqual(start.absMinCoreVoltage);
      }
    });
  }

  it('measure only tests just the current setting', () => {
    expect(svc.buildPlan({ ...base, mode: 'measure' }, start).length).toBe(1);
  });

  it('voltage mode steps down by the chosen amount from the start', () => {
    const plan = svc.buildPlan(base, start);
    expect(plan[0]).toEqual({ freq: 525, volt: 1150 });
    expect(plan[1]).toEqual({ freq: 525, volt: 1140 });
  });

  it('a start already at the floor gives only the baseline', () => {
    const plan = svc.buildPlan(base, { ...start, coreVoltage: 1000 });
    expect(plan.length).toBe(1);
  });

  it('is capped at 12 steps', () => {
    expect(svc.buildPlan({ ...base, stepMv: 5 }, { ...start, coreVoltage: 1400 }).length).toBeLessThanOrEqual(12);
  });
  it('a couple of rejected shares do not fail a step', () => {
    const t = svc as unknown as { rejTooHigh(r: number, n: number): boolean; baseRej: number };
    t.baseRej = 0;
    expect(t.rejTooHigh(1, 30)).toBeFalse();   // one reject in 30 shares is noise
    expect(t.rejTooHigh(3, 40)).toBeFalse();   // fewer than 4 rejects is noise
    expect(t.rejTooHigh(6, 100)).toBeTrue();   // a real rise
  });

  it('rejects are judged against the miner\'s own normal level', () => {
    const t = svc as unknown as { rejTooHigh(r: number, n: number): boolean; baseRej: number };
    t.baseRej = 4;                             // noisy pool: 4% normal
    expect(t.rejTooHigh(8, 100)).toBeFalse();  // 8% is within 2x + 1.5
    expect(t.rejTooHigh(12, 100)).toBeTrue();
  });
});
