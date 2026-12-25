import { createContext, useEffect, useMemo, type ReactNode } from 'react';
import type { AdminApi } from '../api/AdminApi';
import { LiveEvents, type Timers } from './LiveEvents';

/** The screens' shared event stream; undefined where there is none, and they poll. */
export const LiveContext = createContext<LiveEvents | undefined>(undefined);

const TIMERS: Timers = {
  set: (work, ms) => window.setTimeout(work, ms),
  clear: (timer) => window.clearTimeout(timer as number | undefined),
};

/** Shares one event stream among `children`. `enabled` is whether the user may have it. */
export function LiveProvider({ api, enabled, children }: { api: AdminApi; enabled: boolean; children: ReactNode }) {
  const live = useMemo(
    () => (enabled ? new LiveEvents((say, signal) => api.watchEvents(say, signal), TIMERS) : undefined),
    [api, enabled],
  );
  useEffect(() => () => live?.close(), [live]);
  return <LiveContext value={live}>{children}</LiveContext>;
}
