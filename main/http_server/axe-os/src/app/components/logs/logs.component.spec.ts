import { provideRouter } from '@angular/router';
import { ANSIPipe } from 'src/app/pipes/ansi.pipe';
import { CommonModule } from '@angular/common';
import { SystemApiService } from 'src/app/services/system.service';
import { provideHttpClient } from '@angular/common/http';
import { TooltipDirective } from '../../directives/tooltip.directive';
import { ReactiveFormsModule } from '@angular/forms';
import { provideToastr } from 'ngx-toastr';
import { LogsComponent } from './logs.component';
import { ComponentFixture, TestBed } from '@angular/core/testing';

describe('LogsComponent', () => {
  let component: LogsComponent;
  let fixture: ComponentFixture<LogsComponent>;

  beforeEach(async () => {
    await TestBed.configureTestingModule({
      declarations: [LogsComponent],
      imports: [
        CommonModule,
        ReactiveFormsModule,
        TooltipDirective,
        ANSIPipe
      ],
      providers: [
        provideRouter([]),
        provideToastr(),
        provideHttpClient(),
        SystemApiService
      ]
    })
    .compileComponents();
    
    fixture = TestBed.createComponent(LogsComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  describe('log buffer size', () => {
    beforeEach(() => {
      // start every test from a clean saved setting and a fresh component
      try { localStorage.removeItem('logsMaxLines'); } catch { /* ignore */ }
      fixture = TestBed.createComponent(LogsComponent);
      component = fixture.componentInstance;
      fixture.detectChanges();
    });

    afterEach(() => {
      try { localStorage.removeItem('logsMaxLines'); } catch { /* ignore */ }
    });

    it('should default to 256 lines', () => {
      expect(component.getMaxLogs()).toBe(256);
    });

    it('should clamp out-of-range values', () => {
      component.form.get('maxLogs')?.setValue(10);
      expect(component.getMaxLogs()).toBe(50);
      component.form.get('maxLogs')?.setValue(999999);
      expect(component.getMaxLogs()).toBe(5000);
    });

    it('should step up and down within the allowed range', () => {
      component.form.get('maxLogs')?.setValue(5000);
      component.changeMaxLogs(50);
      expect(component.getMaxLogs()).toBe(5000);
      component.form.get('maxLogs')?.setValue(60);
      component.changeMaxLogs(-50);
      expect(component.getMaxLogs()).toBe(50);
    });

    it('should trim existing lines when the size is reduced', () => {
      component.form.get('maxLogs')?.setValue(500);
      for (let i = 0; i < 300; i++) {
        component.logs.push({ className: 'x', text: `line ${i}` });
      }
      component.form.get('maxLogs')?.setValue(100);
      expect(component.logs.length).toBe(100);
      expect(component.logs[0].text).toBe('line 200');
    });
  });
});
