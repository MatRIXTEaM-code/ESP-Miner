import { CommonModule } from '@angular/common';
import { Component } from '@angular/core';
import { ToastrService } from 'ngx-toastr';

import { DiagResult, DiagService, Finding } from '../../services/diag.service';

@Component({
  selector: 'app-diagnostics',
  templateUrl: './diagnostics.component.html',
  standalone: true,
  imports: [CommonModule],
  styleUrls: ['./diagnostics.component.scss']
})
export class DiagnosticsComponent {
  public result?: DiagResult;
  public running = false;
  public showReport = false;

  constructor(private diag: DiagService, private toastr: ToastrService) {}

  public async run(): Promise<void> {
    if (this.running) { return; }
    this.running = true;
    try {
      this.result = await this.diag.run();
    } catch {
      this.toastr.error('The check could not finish');
    }
    this.running = false;
  }

  public get problems(): Finding[] { return (this.result?.findings || []).filter(f => f.level === 'bad'); }
  public get checks(): Finding[] { return (this.result?.findings || []).filter(f => f.level === 'warn'); }
  public get goods(): Finding[] { return (this.result?.findings || []).filter(f => f.level === 'ok'); }

  public readonly C = 2 * Math.PI * 52;
  /** 100 when everything is fine; each problem costs 25 points and each thing to check 8. */
  public get score(): number { return Math.max(0, 100 - this.problems.length * 25 - this.checks.length * 8); }
  public get scoreClass(): string { return this.problems.length ? 'bad' : this.checks.length ? 'ok' : 'good'; }
  public get dash(): string { return `${this.score / 100 * this.C} ${this.C}`; }
  public get verdict(): string {
    if (this.problems.length) { return this.problems.length + ' problem' + (this.problems.length === 1 ? '' : 's') + ' found'; }
    if (this.checks.length) { return this.checks.length + ' thing' + (this.checks.length === 1 ? '' : 's') + ' to check'; }
    return 'All good';
  }
  public icon(area: string): string {
    const a = area.toLowerCase();
    if (a.includes('wi-fi')) { return 'pi-wifi'; }
    if (a.includes('mem')) { return 'pi-database'; }
    if (a.includes('fan')) { return 'pi-sync'; }
    if (a.includes('temp') || a.includes('regul')) { return 'pi-sun'; }
    if (a.includes('power')) { return 'pi-bolt'; }
    if (a.includes('share') || a.includes('hash')) { return 'pi-chart-line'; }
    if (a.includes('pool')) { return 'pi-server'; }
    if (a.includes('event')) { return 'pi-history'; }
    if (a.includes('reset') || a.includes('software')) { return 'pi-refresh'; }
    return 'pi-check-circle';
  }

  public async copy(): Promise<void> {
    if (!this.result) { return; }
    try {
      await navigator.clipboard.writeText(this.result.report);
      this.toastr.success('Report copied');
    } catch {
      this.showReport = true;
      this.toastr.info('Could not copy automatically. Select the text below and copy it.');
    }
  }

  public download(): void {
    if (!this.result) { return; }
    const blob = new Blob([this.result.report], { type: 'text/plain' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `bitaxe-diagnostics-${new Date().toISOString().slice(0, 16).replace(/[:T]/g, '-')}.txt`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 2000);
  }
}
