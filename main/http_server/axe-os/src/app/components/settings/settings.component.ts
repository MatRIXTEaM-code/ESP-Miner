import { Component, ViewChild, AfterViewInit } from '@angular/core';
import { CommonModule } from '@angular/common';
import { FormGroup } from '@angular/forms';
import { Observable } from 'rxjs';
import { EditComponent } from '../edit/edit.component';
import { OtpSettingsComponent } from '../otp-settings/otp-settings.component';
import { MqttSettingsComponent } from '../mqtt-settings/mqtt-settings.component';
import { BackupSettingsComponent } from '../backup-settings/backup-settings.component';
import { AlertsSettingsComponent } from '../alerts-settings/alerts-settings.component';
import { AutomationSettingsComponent } from '../automation-settings/automation-settings.component';

@Component({
    selector: 'app-settings',
    templateUrl: './settings.component.html',
    standalone: true,
    imports: [CommonModule, EditComponent, OtpSettingsComponent, MqttSettingsComponent, AlertsSettingsComponent, AutomationSettingsComponent, BackupSettingsComponent]
})
export class SettingsComponent implements AfterViewInit {
  form$!: Observable<FormGroup | null>;

  @ViewChild(EditComponent) editComponent!: EditComponent;

  constructor() {}

  ngAfterViewInit() {
    this.form$ = this.editComponent.form$;
  }
}
