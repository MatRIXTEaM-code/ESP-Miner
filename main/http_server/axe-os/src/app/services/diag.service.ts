import { HttpClient } from '@angular/common/http';
import { Injectable } from '@angular/core';
import { firstValueFrom, timeout } from 'rxjs';

import { SystemAsic, SystemInfo } from '../generated/models';

export type FindingLevel = 'ok' | 'warn' | 'bad';
export interface Finding { level: FindingLevel; area: string; text: string; }
export interface DiagResult { findings: Finding[]; report: string; when: Date; }

interface AlertsSummary {
  enabled: boolean; hasUrl: boolean; urlHost: string; mode: number; quietEnabled: boolean; quietStart: number; quietEnd: number;
  digestEnabled: boolean; weeklyEnabled: boolean; digestMinute: number; timezone: string; everSent: boolean; lastStatus: number; lastSecondsAgo: number;
}
interface MinerEvent { id: number; time: number; uptime: number; level: string; message: string; }

/**
 * Reads the miner and builds (a) a short list of findings and (b) a plain-text report for support.
 * Passwords and similar secrets are never included; wallet addresses are shortened.
 */
@Injectable({ providedIn: 'root' })
export class DiagService {
  constructor(private http: HttpClient) {}

  private static readonly SECRET = /pass|pwd|secret|token|key|totp|otp|cert|scriptsig/i;

  private get<T>(url: string): Promise<T | null> {
    return firstValueFrom(this.http.get<T>(url).pipe(timeout(15000))).catch(() => null);
  }

  public mask(v: string): string {
    return v && v.length > 14 ? `${v.slice(0, 6)}...${v.slice(-4)}` : v;
  }

  /** Copy with secrets dropped and pool user names shortened. */
  public clean(o: unknown, key = ''): unknown {
    if (Array.isArray(o)) { return o.map(x => this.clean(x, key)); }
    if (o && typeof o === 'object') {
      const r: Record<string, unknown> = {};
      for (const k of Object.keys(o as Record<string, unknown>)) {
        if (DiagService.SECRET.test(k)) { continue; }
        r[k] = this.clean((o as Record<string, unknown>)[k], k);
      }
      return r;
    }
    if (typeof o === 'string' && /user$/i.test(key)) { return this.mask(o); }
    return o;
  }

  private f(n: unknown, d = 1): string { const v = Number(n); return isFinite(v) ? v.toFixed(d) : '-'; }

  public uptimeText(s: number): string {
    s = Number(s) || 0;
    const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
    return `${d}d ${h}h ${m}m`;
  }

  public async run(): Promise<DiagResult> {
    const [info, asic, ev, alerts] = await Promise.all([
      this.get<SystemInfo>('/api/system/info'),
      this.get<SystemAsic>('/api/system/asic'),
      this.get<{ newest: number; events: MinerEvent[] }>('/api/events?after=0'),
      this.get<AlertsSummary>('/api/alerts'),
    ]);
    return DiagService.analyse(info, asic, ev?.events ?? null, this, this.loadLab(), alerts);
  }

  private loadLab(): { ts: number; freq: number; volt: number; watts: number; ths: number; jth: number; asicTemp: number; rejPct: number; verdict: string }[] {
    try { return JSON.parse(localStorage.getItem('bxLabResults') || '[]').slice(-20); } catch { return []; }
  }

  /** Pure function (no network) so it can be unit tested. */
  public static analyse(
    info: SystemInfo | null, asic: SystemAsic | null, events: MinerEvent[] | null, svc: DiagService,
    lab: { ts: number; freq: number; volt: number; watts: number; ths: number; jth: number; asicTemp: number; rejPct: number; verdict: string }[] = [],
    alerts: AlertsSummary | null = null,
  ): DiagResult {
    const F: Finding[] = [];
    const ok = (area: string, text: string) => F.push({ level: 'ok', area, text });
    const warn = (area: string, text: string) => F.push({ level: 'warn', area, text });
    const bad = (area: string, text: string) => F.push({ level: 'bad', area, text });
    const f = (n: unknown, d = 1) => svc['f'](n, d);
    const L: string[] = [];
    const H = (t: string) => L.push('', `== ${t} ==`);

    L.push('BITAXE DIAGNOSTICS REPORT', `Generated: ${new Date().toString()}`, `Browser: ${typeof navigator !== 'undefined' ? navigator.userAgent : '-'}`);

    if (!info) {
      bad('Connection', 'Could not read the miner. Is it on and reachable?');
      return { findings: F, report: L.join('\n') + '\n\n(system information unavailable)\n', when: new Date() };
    }

    // ---- device and software
    H('Device');
    L.push(`Model: ${asic?.deviceModel ?? '-'}   ASIC: ${info.ASICModel} x ${asic?.asicCount ?? '-'}   Board: ${info.boardVersion}`);
    L.push(`Firmware: ${info.version}   AxeOS: ${info.axeOSVersion}   ESP-IDF: ${info.idfVersion}   Running partition: ${info.runningPartition}`);
    L.push(`Uptime: ${svc.uptimeText(info.uptimeSeconds)}   Total uptime: ${svc.uptimeText(info.totalUptimeSeconds ?? 0)}   Last reset: ${info.resetReason}`);
    L.push(`Custom web UI: ${info.useCustomWWW ? 'on' : 'off'}   Overclock: ${info.overclockEnabled ? 'on' : 'off'}   Mining paused: ${info.miningPaused ? 'yes' : 'no'}`);

    if (info.version && info.axeOSVersion && info.version !== info.axeOSVersion && !info.useCustomWWW && !/^(unified|\s*)$/i.test(String(info.axeOSVersion))) {
      warn('Software', `Firmware ${info.version} and web UI ${info.axeOSVersion} differ. Flash both from the same build.`);
    } else { ok('Software', `Firmware ${info.version}`); }
    if (/panic|watchdog|brownout/i.test(String(info.resetReason))) {
      bad('Reset', `The last restart looks like a fault: ${info.resetReason}.`);
    } else { ok('Reset', `Last restart: ${info.resetReason}`); }
    if (info.useCustomWWW) { warn('Software', 'The custom web UI is switched on. It is an old UI served from storage and can disagree with the firmware.'); }

    // ---- memory
    H('Memory');
    L.push(`Free heap ${info.freeHeap} B   internal free ${info.freeHeapInternal} B   lowest free ever ${info.minFreeHeap} B   largest block ${info.maxAllocHeap} B   CPU ${f(info.cpuUsage, 0)}%`);
    if (info.minFreeHeap > 0 && info.minFreeHeap < 20000) { warn('Memory', `Free memory dipped to ${info.minFreeHeap} bytes since boot. Low memory can freeze the web page or cause restarts.`); }
    else if (info.freeHeapInternal > 0 && info.freeHeapInternal < 30000) { warn('Memory', `Only ${info.freeHeapInternal} bytes of internal memory free right now.`); }
    else { ok('Memory', 'Memory looks healthy.'); }

    // ---- network
    H('Network');
    L.push(`SSID ${info.ssid}   IP ${info.ipv4}   RSSI ${info.wifiRSSI} dBm   status ${info.wifiStatus}   host ${info.hostname}`);
    if (!/connected/i.test(String(info.wifiStatus)) && !info.apEnabled) { bad('Wi-Fi', `Wi-Fi status: ${info.wifiStatus}.`); }
    else if (info.wifiRSSI < -80) { bad('Wi-Fi', `Very weak signal (${info.wifiRSSI} dBm). Move the miner closer or add an access point.`); }
    else if (info.wifiRSSI < -70) { warn('Wi-Fi', `Weak signal (${info.wifiRSSI} dBm). Below -70 dBm can cause dropouts.`); }
    else { ok('Wi-Fi', `Signal ${info.wifiRSSI} dBm`); }

    // ---- mining
    H('Mining');
    const ths = (Number(info.hashRate_1m) || 0) / 1000;
    const expectedThs = (Number(info.expectedHashrate) || 0) / 1000;
    const jth = ths > 0 ? Number(info.power) / ths : 0;
    L.push(`Frequency set ${info.frequency} MHz, actual ${f(info.actualFrequency, 0)} MHz   Core voltage set ${info.coreVoltage} mV, actual ${f(info.coreVoltageActual, 0)} mV`);
    L.push(`Hashrate 1m ${f(ths, 2)} TH/s   10m ${f(info.hashRate_10m / 1000, 2)}   1h ${f(info.hashRate_1h / 1000, 2)}   expected ${f(expectedThs, 2)} TH/s`);
    L.push(`Power ${f(info.power)} W (limit ${info.maxPower} W)   Input ${f(info.voltage, 0)} mV   Current ${f(info.current, 0)} mA   Efficiency ${jth > 0 ? f(jth, 2) : '-'} J/TH`);
    L.push(`ASIC ${f(info.temp)} C   ${Number(info.temp2) > 0 ? 'ASIC2 ' + f(info.temp2) + ' C   ' : ''}   VR ${f(info.vrTemp)} C   Target ${info.temptarget} C   Fan ${f(info.fanspeed, 0)}% / ${info.fanrpm} rpm${info.fan2rpm ? ' / ' + info.fan2rpm + ' rpm' : ''}   auto fan ${info.autofanspeed ? 'on' : 'off'}`);
    const acc = Number(info.sharesAccepted) || 0, rej = Number(info.sharesRejected) || 0;
    const rejPct = acc + rej > 0 ? (rej / (acc + rej)) * 100 : 0;
    L.push(`Shares accepted ${acc}   rejected ${rej} (${f(rejPct, 2)}%)   ASIC error ${f(info.errorPercentage, 2)}%   Best diff ${info.bestDiff}   Session best ${info.bestSessionDiff}`);
    (info.sharesRejectedReasons || []).forEach(r => L.push(`   reject: ${JSON.stringify(r)}`));
    if (info.hashrateMonitor?.asics?.length) {
      L.push(`Per-ASIC errors: ${info.hashrateMonitor.asics.map((a, i) => `#${i + 1} ${a.errorCount} errors, ${f(a.total, 1)} GH/s`).join('   ')}`);
    }
    if (info.hardware_fault) { bad('Hardware', `Hardware fault: ${info.hardware_fault}`); }
    if (info.power_fault) { bad('Power', `Power fault: ${info.power_fault}`); }
    if (info.overheat_mode) { bad('Temperature', 'The miner is in overheat protection mode.'); }

    const t = Math.max(Number(info.temp) || 0, Number(info.temp2) || 0);
    if (t >= 70) { bad('Temperature', `ASIC at ${f(t)} C is very close to the 75 C protection limit.`); }
    else if (t >= 65) { warn('Temperature', `ASIC at ${f(t)} C is warm.`); }
    else if (t > 0) { ok('Temperature', `ASIC ${f(t)} C`); }
    const vr = Number(info.vrTemp) || 0;
    if (vr >= 95) { bad('Regulator', `Voltage regulator at ${f(vr)} C is close to its 105 C limit.`); }
    else if (vr >= 85) { warn('Regulator', `Voltage regulator at ${f(vr)} C is warm.`); }
    else if (vr > 0) { ok('Regulator', `Regulator ${f(vr)} C`); }

    if (!info.miningPaused && Number(info.fanspeed) >= 30 && Number(info.fanrpm) === 0) { bad('Fan', `Fan is set to ${info.fanspeed}% but reports 0 rpm. Check the fan cable and that it is not blocked.`); }
    else if (Number(info.fanrpm) > 0) { ok('Fan', `Fan ${info.fanrpm} rpm at ${info.fanspeed}%`); }

    const nominalMv = (Number(info.nominalVoltage) || 0) * 1000;
    if (nominalMv > 0 && Number(info.voltage) > 0) {
      const dev = Math.abs(Number(info.voltage) - nominalMv) / nominalMv;
      if (dev > 0.15) { bad('Power input', `Input voltage ${f(info.voltage, 0)} mV is ${f(dev * 100, 0)}% from the expected ${nominalMv} mV. Check the power supply and cable.`); }
      else if (dev > 0.08) { warn('Power input', `Input voltage ${f(info.voltage, 0)} mV is ${f(dev * 100, 0)}% from the expected ${nominalMv} mV.`); }
      else { ok('Power input', `Input ${f(info.voltage, 0)} mV`); }
    }
    if (Number(info.maxPower) > 0 && Number(info.power) > Number(info.maxPower) * 1.1) { warn('Power', `Drawing ${f(info.power)} W, above the rated ${info.maxPower} W.`); }
    if (Number(info.coreVoltage) > 0 && Number(info.coreVoltageActual) > 0) {
      const dv = Math.abs(Number(info.coreVoltageActual) - Number(info.coreVoltage)) / Number(info.coreVoltage);
      if (dv > 0.08) { warn('Core voltage', `Actual core voltage ${f(info.coreVoltageActual, 0)} mV is ${f(dv * 100, 0)}% from the ${info.coreVoltage} mV that is set.`); }
    }

    const up = Number(info.uptimeSeconds) || 0;
    if (!info.miningPaused && up > 900 && expectedThs > 0) {
      const h1 = (Number(info.hashRate_1h) || 0) / 1000;
      if (up > 3600 && h1 < expectedThs * 0.8) { warn('Hashrate', `1-hour hashrate ${f(h1, 2)} TH/s is ${f((1 - h1 / expectedThs) * 100, 0)}% below the expected ${f(expectedThs, 2)} TH/s.`); }
      else { ok('Hashrate', `${f(ths, 2)} TH/s (expected ${f(expectedThs, 2)})`); }
    }
    if (!info.miningPaused && up > 600 && ths < 0.01) { bad('Hashrate', 'The miner is not hashing.'); }
    if (info.miningPaused) { warn('Mining', 'Mining is paused.'); }

    if (acc + rej >= 50) {
      if (rejPct > 3) { bad('Shares', `${f(rejPct, 2)}% of shares are rejected. Check the pool and the stability of your settings.`); }
      else if (rejPct > 1) { warn('Shares', `${f(rejPct, 2)}% of shares are rejected (under 1% is normal).`); }
      else { ok('Shares', `Rejects ${f(rejPct, 2)}%`); }
    }
    if (Number(info.errorPercentage) > 2) { warn('ASIC errors', `The ASIC reports ${f(info.errorPercentage, 2)}% hardware errors. High errors often mean too little voltage for the frequency.`); }

    // ---- pool
    H('Pool');
    L.push(`Connection: ${info.poolConnectionInfo}   Using fallback: ${info.isUsingFallbackStratum ? 'yes' : 'no'}   Difficulty ${info.poolDifficulty}   Response ${f(info.responseTime, 0)} ms`);
    L.push(`Pool: ${info.stratumURL}:${info.stratumPort} (${info.stratumTLS ? 'TLS' : 'plain'})   user ${svc.mask(String(info.stratumUser ?? ''))}`);
    if (/not|no |fail|disconnect/i.test(String(info.poolConnectionInfo || ''))) { bad('Pool', `Pool problem: ${info.poolConnectionInfo}`); }
    else if (info.isUsingFallbackStratum) { warn('Pool', 'The miner is on the fallback pool, so the main one is unreachable.'); }
    else if (info.poolConnectionInfo) { ok('Pool', String(info.poolConnectionInfo)); }
    if (Number(info.responseTime) > 800) { warn('Pool', `Slow pool responses (${f(info.responseTime, 0)} ms).`); }

    // ---- Discord / alerts (the address itself is never shown, only its host)
    if (alerts) {
      H('Discord / alerts');
      const mins = (m: number) => `${String(Math.floor(m / 60)).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`;
      L.push(`Web address saved: ${alerts.hasUrl ? 'yes (' + (alerts.urlHost || '?') + ')' : 'no'}   Alerts: ${alerts.enabled ? 'on' : 'off'}   Mode: ${alerts.mode === 2 ? 'everything' : 'important only'}`);
      L.push(`Quiet hours: ${alerts.quietEnabled ? mins(alerts.quietStart) + ' to ' + mins(alerts.quietEnd) : 'off'}   Daily digest: ${alerts.digestEnabled ? 'on at ' + mins(alerts.digestMinute) : 'off'}   Weekly: ${alerts.weeklyEnabled ? 'on' : 'off'}   Time zone: ${alerts.timezone || '-'}`);
      L.push(alerts.everSent ? `Last send: HTTP ${alerts.lastStatus} (${alerts.lastSecondsAgo >= 0 ? svc.uptimeText(alerts.lastSecondsAgo) + ' ago' : 'unknown'})` : 'Last send: none since the last restart');
      if (!alerts.hasUrl) { warn('Discord', 'No Discord web address is saved yet. Paste it on the Alerts card and press Save.'); }
      else if (!alerts.enabled) { warn('Discord', 'A web address is saved but alerts are switched off.'); }
      else if (alerts.everSent && !(alerts.lastStatus >= 200 && alerts.lastStatus < 300)) {
        warn('Discord', alerts.lastStatus === 0
          ? 'The last alert could not be sent (no connection to Discord). See the Events list below for the reason.'
          : `Discord refused the last alert (HTTP ${alerts.lastStatus}). Check the web address.`);
      }
      else if (alerts.everSent) { ok('Discord', 'The last alert was delivered.'); }
      else { ok('Discord', 'Alerts are on. Press Send test on the Alerts card to check delivery.'); }
    }

    // ---- recent events
    if (events) {
      H(`Recent events (${events.length}, newest last)`);
      events.slice(-40).forEach(e => L.push(`${e.time > 0 ? new Date(e.time * 1000).toLocaleString() : 'up ' + svc.uptimeText(e.uptime)}  ${e.level.toUpperCase().padEnd(5)}  ${e.message}`));
      const problems = events.filter(e => e.level !== 'info');
      if (problems.length) { warn('Events', `${problems.length} warning or error event(s) since the last restart. Latest: ${problems[problems.length - 1].message}`); }
      else { ok('Events', 'No warnings or errors logged since the last restart.'); }
    }

    // ---- lab
    if (lab.length) {
      H('Efficiency Lab (last 20 measurements)');
      lab.forEach(r => L.push(`${new Date(r.ts).toLocaleString()}  ${r.freq} MHz / ${r.volt} mV  ${f(r.watts)} W  ${f(r.ths, 2)} TH/s  ${f(r.jth, 2)} J/TH  ${f(r.asicTemp, 0)} C  rejects ${f(r.rejPct)}%  ${r.verdict}`));
    }

    // ---- settings
    H('Settings (secrets removed, pool user names shortened)');
    const s = svc.clean({
      hostname: info.hostname, frequency: info.frequency, coreVoltage: info.coreVoltage, overclockEnabled: info.overclockEnabled,
      autofanspeed: info.autofanspeed, manualFanSpeed: info.manualFanSpeed, minFanSpeed: info.minFanSpeed, temptarget: info.temptarget,
      display: info.display, rotation: info.rotation, statsFrequency: info.statsFrequency, pools: info.pools,
      primaryPoolIndex: info.primaryPoolIndex, secondaryPoolIndex: info.secondaryPoolIndex,
    });
    L.push(JSON.stringify(s, null, 2));

    // findings first in the report
    const order: Record<FindingLevel, number> = { bad: 0, warn: 1, ok: 2 };
    F.sort((a, b) => order[a.level] - order[b.level]);
    const problems = F.filter(x => x.level !== 'ok');
    L.splice(3, 0, '', '== Findings ==', ...(problems.length ? problems.map(x => `- [${x.level === 'bad' ? 'PROBLEM' : 'CHECK'}] ${x.area}: ${x.text}`) : ['- Nothing unusual found.']));
    return { findings: F, report: L.join('\n') + '\n', when: new Date() };
  }
}
