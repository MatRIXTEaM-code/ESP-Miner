import { Injectable } from '@angular/core';
import { catchError, of, switchMap, timer } from 'rxjs';

import { SystemApiService } from './system.service';

/**
 * Puts the live hashrate and chip temperature at the start of the browser tab title,
 * for example "1.07 TH/s · 44°C · AxeOS Scoreboard", so you can see it from another tab.
 */
@Injectable({ providedIn: 'root' })
export class TabTitleService {
  private prefix = '';
  private applying = false;

  constructor(private system: SystemApiService) {}

  public start(): void {
    const el = document.querySelector('title');
    if (el && typeof MutationObserver !== 'undefined') {
      new MutationObserver(() => this.apply()).observe(el, { childList: true, characterData: true, subtree: true });
    }
    timer(0, 5000)
      .pipe(switchMap(() => this.system.getInfo().pipe(catchError(() => of(null)))))
      .subscribe(info => {
        if (!info) {
          this.prefix = '';
        } else {
          const gh = Number(info.hashRate) || 0;
          const temp = Number(info.temp) || 0;
          const rate = gh >= 1000 ? `${(gh / 1000).toFixed(2)} TH/s` : `${gh.toFixed(0)} GH/s`;
          this.prefix = `${rate} · ${Math.round(temp)}°C`;
        }
        this.apply();
      });
  }

  private apply(): void {
    if (this.applying) {
      return;
    }
    this.applying = true;
    try {
      let base = document.title || 'AxeOS';
      // strip a prefix we added earlier, then add the current one
      base = base.replace(/^\d+(\.\d+)? (TH|GH)\/s · \d+°C · /, '');
      const next = this.prefix ? `${this.prefix} · ${base}` : base;
      if (document.title !== next) {
        document.title = next;
      }
    } finally {
      this.applying = false;
    }
  }
}
