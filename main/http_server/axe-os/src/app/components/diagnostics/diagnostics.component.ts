import { CommonModule } from '@angular/common';
import { Component } from '@angular/core';
import { ToastrService } from 'ngx-toastr';

import { DiagResult, DiagService, Finding } from '../../services/diag.service';

@Component({
  selector: 'app-diagnostics',
  templateUrl: './diagnostics.component.html',
  standalone: true,
  imports: [CommonModule]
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
