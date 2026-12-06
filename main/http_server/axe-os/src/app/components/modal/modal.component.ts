import { Component, ElementRef, Input, Output, EventEmitter, OnInit, OnDestroy } from '@angular/core';

@Component({
    selector: 'app-modal',
    templateUrl: './modal.component.html',
    styleUrls: ['./modal.component.scss'],
    standalone: false
})
export class ModalComponent implements OnInit, OnDestroy {
  private _isVisible = false;

  @Input()
  get isVisible(): boolean {
    return this._isVisible;
  }
  set isVisible(val: boolean) {
    if (this._isVisible !== val) {
      this._isVisible = val;
      if (!val) {
        this.close.emit();
      }
    }
  }

  @Input() headline: string = '';
  @Input() closable: boolean = true;

  @Output() close = new EventEmitter<void>();

  constructor(private host: ElementRef<HTMLElement>) {}

  // Move the modal to <body> so no card/transform ancestor can trap its fixed positioning.
  ngOnInit(): void {
    document.body.appendChild(this.host.nativeElement);
  }

  ngOnDestroy(): void {
    this.host.nativeElement.remove();
  }
}

