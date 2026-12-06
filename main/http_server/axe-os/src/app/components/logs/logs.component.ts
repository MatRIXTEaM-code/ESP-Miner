import { AfterViewChecked, Component, Input, OnInit, ElementRef, OnDestroy, ViewChild, HostListener } from '@angular/core';
import { FormBuilder, FormGroup, Validators, FormsModule, ReactiveFormsModule } from '@angular/forms';
import { Subscription } from 'rxjs';
import { ToastrService } from 'ngx-toastr';
import { WebsocketService } from 'src/app/services/web-socket.service';
import { SystemApiService } from 'src/app/services/system.service';
import { TooltipDirective } from '../../directives/tooltip.directive';
import { ANSIPipe } from '../../pipes/ansi.pipe';

@Component({
  selector: 'app-logs',
  templateUrl: './logs.component.html',
  styleUrl: './logs.component.scss',
  imports: [FormsModule, ReactiveFormsModule, TooltipDirective, ANSIPipe]
})
export class LogsComponent implements OnInit, OnDestroy, AfterViewChecked {
  public loadingLogs: boolean = false;

  public form!: FormGroup;

  public logs: { className: string, text: string }[] = [];

  private websocketSubscription?: Subscription;

  public stopScroll: boolean = false;

  public static readonly MIN_LOGS = 50;
  public static readonly MAX_LOGS = 5000;
  public static readonly DEFAULT_LOGS = 256;
  public static readonly LOG_STEP = 50;
  private static readonly STORAGE_KEY = 'logsMaxLines';

  @ViewChild('scrollContainer') private scrollContainer!: ElementRef;

  @Input() uri = '';

  constructor(
    private fb: FormBuilder,
    private websocketService: WebsocketService,
    private systemApiService: SystemApiService,
    private toastr: ToastrService,
  ) {}

  ngOnInit(): void {
    this.subscribeLogs();

    this.form = this.fb.group({
      filter: ["", [Validators.required]],
      maxLogs: [
        LogsComponent.loadMaxLogs(),
        [Validators.required, Validators.min(LogsComponent.MIN_LOGS), Validators.max(LogsComponent.MAX_LOGS)]
      ]
    });

    this.form.get('maxLogs')?.valueChanges.subscribe(() => {
      this.trimLogs();
      LogsComponent.saveMaxLogs(this.getMaxLogs());
    });
  }

  private static loadMaxLogs(): number {
    try {
      const stored = Number(localStorage.getItem(LogsComponent.STORAGE_KEY));
      if (Number.isFinite(stored) && stored >= LogsComponent.MIN_LOGS && stored <= LogsComponent.MAX_LOGS) {
        return Math.round(stored);
      }
    } catch {
      // storage unavailable (private mode etc.) - use the default
    }
    return LogsComponent.DEFAULT_LOGS;
  }

  private static saveMaxLogs(value: number) {
    try {
      localStorage.setItem(LogsComponent.STORAGE_KEY, String(value));
    } catch {
      // ignore
    }
  }

  /** Current buffer size, always clamped to the allowed range. */
  public getMaxLogs(): number {
    const value = Number(this.form?.get('maxLogs')?.value);
    if (!Number.isFinite(value)) {
      return LogsComponent.DEFAULT_LOGS;
    }
    return Math.min(LogsComponent.MAX_LOGS, Math.max(LogsComponent.MIN_LOGS, Math.round(value)));
  }

  public changeMaxLogs(delta: number) {
    this.form.get('maxLogs')?.setValue(
      Math.min(LogsComponent.MAX_LOGS, Math.max(LogsComponent.MIN_LOGS, this.getMaxLogs() + delta))
    );
  }

  public get logStep(): number {
    return LogsComponent.LOG_STEP;
  }

  private trimLogs() {
    const max = this.getMaxLogs();
    if (this.logs.length > max) {
      this.logs.splice(0, this.logs.length - max);
    }
  }

  ngOnDestroy(): void {
    this.websocketSubscription?.unsubscribe();
    this.clearLogs();
  }

  private logBuffer: string = '';

  private subscribeLogs() {
    this.websocketSubscription = this.websocketService.ws$.subscribe({
        next: (val) => {
          this.logBuffer += val;

          // Only process when we have a complete line (ending with newline)
          if (this.logBuffer.endsWith('\n')) {
            const completeLine = this.logBuffer;
            this.logBuffer = '';

            const matches = completeLine.matchAll(/\[(\d+;\d+)m(.*?)(?=\[|\n|$)/g);
            let className = 'ansi-white'; // default color

            for (const match of matches) {
              const colorCode = match[1].split(';')[1];
              switch (colorCode) {
                case '31': className = 'ansi-red'; break;
                case '32': className = 'ansi-green'; break;
                case '33': className = 'ansi-yellow'; break;
                case '34': className = 'ansi-blue'; break;
                case '35': className = 'ansi-magenta'; break;
                case '36': className = 'ansi-cyan'; break;
                case '37': className = 'ansi-white'; break;
              }
            }

            // Get current filter value from form
            const currentFilter = this.form?.get('filter')?.value;

            if (!currentFilter || completeLine.includes(currentFilter)) {
              this.logs.push({ className: `max-w-full text-monospace ${className}`, text: completeLine });
            }

            this.trimLogs();
          }
        },
        error: (error) => {
          this.toastr.error("Error opening websocket connection");
        }
      })
  }

  public clearLogs() {
    this.logs.length = 0;
  }

  public downloadLogs() {
    this.loadingLogs = true;
    this.systemApiService.downloadLogs(this.uri).subscribe({
      next: (blob) => {
        const url = window.URL.createObjectURL(blob);
        const a = document.createElement('a');
        a.style.display = 'none';
        a.href = url;
        a.download = 'bitaxe-logs.txt';
        document.body.appendChild(a);
        a.click();
        window.URL.revokeObjectURL(url);
        this.toastr.success("Logs downloaded successfully");
        this.loadingLogs = false;
      },
      error: (error) => {
        console.error('There was a problem with the log download:', error);
        this.toastr.error("Failed to download logs");
        this.loadingLogs = false;
      }
    });
  }

  ngAfterViewChecked(): void {
    if(this.stopScroll == true){
      return;
    }
    if (this.scrollContainer?.nativeElement != null) {
      this.scrollContainer.nativeElement.scrollTo({ left: 0, top: this.scrollContainer.nativeElement.scrollHeight, behavior: 'smooth' });
    }
  }

}
