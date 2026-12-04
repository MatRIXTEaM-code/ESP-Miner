import { CommonModule } from '@angular/common';
import { HttpClient } from '@angular/common/http';
import { Component, OnDestroy, OnInit } from '@angular/core';

import { environment } from '../../../environments/environment';

interface MinerEvent {
  id: number;
  time: number;   // unix seconds, 0 when the miner clock was not set
  uptime: number; // seconds since boot
  level: 'info' | 'warn' | 'error';
  message: string;
}

interface EventsResponse {
  newest: number;
  events: MinerEvent[];
}

const POLL_MS = 5000;
const KEEP = 200;

@Component({
  selector: 'app-events',
  templateUrl: './events.component.html',
  standalone: true,
  imports: [CommonModule]
})
export class EventsComponent implements OnInit, OnDestroy {
  /** newest first */
  public events: MinerEvent[] = [];
  public loaded = false;
  public failed = false;
  public onlyProblems = false;

  private lastId = 0;
  private timer?: ReturnType<typeof setInterval>;

  constructor(private http: HttpClient) {}

  ngOnInit(): void {
    this.poll();
    this.timer = setInterval(() => this.poll(), POLL_MS);
  }

  ngOnDestroy(): void {
    if (this.timer) {
      clearInterval(this.timer);
    }
  }

  private poll(): void {
    if (environment.mock) {
      this.loaded = true;
      return;
    }
    this.http.get<EventsResponse>('/api/events', { params: { after: this.lastId } }).subscribe({
      next: res => {
        this.failed = false;
        this.loaded = true;
        if (res.newest < this.lastId) {
          // the miner restarted: start again from its fresh log
          this.events = [];
          this.lastId = 0;
          return;
        }
        if (res.events.length) {
          this.events = [...res.events.slice().reverse(), ...this.events].slice(0, KEEP);
          this.lastId = res.newest;
        }
      },
      error: () => {
        this.failed = true;
        this.loaded = true;
      }
    });
  }

  public get shown(): MinerEvent[] {
    return this.onlyProblems ? this.events.filter(e => e.level !== 'info') : this.events;
  }

  public when(e: MinerEvent): string {
    if (e.time > 0) {
      return new Date(e.time * 1000).toLocaleString();
    }
    return 'up ' + this.duration(e.uptime);
  }

  private duration(sec: number): string {
    const d = Math.floor(sec / 86400);
    const h = Math.floor((sec % 86400) / 3600);
    const m = Math.floor((sec % 3600) / 60);
    if (d > 0) { return `${d}d ${h}h`; }
    if (h > 0) { return `${h}h ${m}m`; }
    return `${m}m ${sec % 60}s`;
  }

  public levelClass(e: MinerEvent): string {
    return e.level === 'error' ? 'text-red-500' : e.level === 'warn' ? 'text-orange-500' : 'text-secondary';
  }

  public levelLabel(e: MinerEvent): string {
    return e.level === 'error' ? 'Error' : e.level === 'warn' ? 'Warning' : 'Info';
  }
}
