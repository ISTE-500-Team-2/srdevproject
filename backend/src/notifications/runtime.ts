// Owns the email scheduler/worker lifecycle so startup and shutdown do not leave background work
// unmanaged.

import { pruneRegistrations } from '../confirmation/pendingRegistration.js';
import type { Pool } from 'pg';
import type { NotificationConfig } from './config.js';
import { BrevoTransport, NotificationTransportError, SendGridTransport } from './transport.js';
import { notificationJob, renderNotification } from './templates.js';
import { drainNotificationBatches, NotificationSendError } from './worker.js';
import { scheduleExpirationNotifications } from './scheduler.js';
import { checkReaderHealth } from '../serviceNotices.js';
import { errorIdentifier } from '../logSafety.js';


/** A single local tick at a time; database leases coordinate multiple processes. */
export function startNotificationRuntime(pool: Pool, config?: NotificationConfig) {
  // Pending registration data expires even in local environments with email delivery disabled.
  const transport = !config ? undefined : config.provider === 'sendgrid' ? new SendGridTransport(config) : new BrevoTransport(config);
  // What to check depends on who refused: each provider fails an account in its own ways.
  const accountHint = config?.provider === 'sendgrid'
    ? 'check the SendGrid API key, its Mail Send permission and the verified sender'
    : 'check the Brevo key, authorised IPs and credits';
  let stopped = false;
  let pending: Promise<void> | undefined;
  let lastScan = 0;
  const tick = () => {
    if (stopped || pending) return;
    let stage = 'prune_registrations';
    pending = (async () => {
      await pruneRegistrations(pool);
      if (!config || !transport) return;
      // Initial scan plus daily scan. Dispatch still runs once per configured interval.
      if (Date.now() - lastScan >= 24 * 60 * 60 * 1000) {
        stage = 'schedule_expirations';
        await scheduleExpirationNotifications(pool);
        lastScan = Date.now();
      }
      stage = 'dispatch_batch';
      // Keeps sending while full batches come back. The budget leaves a quarter of the interval for
      // the last batch and the reader check, so the next tick is not skipped.
      await drainNotificationBatches(pool, async job => {
        let content: ReturnType<typeof renderNotification>;
        try {
          // A malformed stored job (unknown kind, or a field that would render blank) fails here as unrenderable.
          const { kind, payload } = notificationJob(job.kind, job.payload);
          content = renderNotification(kind, {...payload, timeZone: job.timeZone}, {
            recipientEmail: job.email,
            recipientName: job.firstName,
            senderName: config.senderName,
            senderEmail: config.senderEmail,
            postalAddress: config.postalAddress,
            // The opt-out setting itself, not the top of the profile.
            preferencesUrl: `${config.appOrigin}/profile#notifications`,
          });
        } catch {
          // Rendering happens before any provider request, and the same stored
          // payload would fail again, so this is a definite non-retryable failure.
          throw new NotificationSendError('Notification could not be rendered', { retryable: false, reason: 'render_failed' });
        }
        try {
          return await transport.send({ recipientEmail: job.email, recipientName: job.firstName, ...content });
        } catch (error) {
          if (error instanceof NotificationTransportError && error.classification === 'account') {
            // Every email waits until this is fixed, so say so. The status alone names the problem.
            console.error(`Email provider refused the studio account (${accountHint}); emails stay queued`,
              { status: error.status });
            throw new NotificationSendError('Email provider refused the account', { retryable: false, account: true });
          }
          if (error instanceof NotificationTransportError)
            throw new NotificationSendError('Email provider request was not confirmed', {
              retryable: error.classification === 'transient',
              ambiguous: error.classification === 'ambiguous',
              retryAfterMs: error.retryAfterMs,
            });
          throw error;
        }
      }, { budgetMs: Math.floor(config.intervalMs * 3 / 4), stopping: () => stopped });
      stage = 'reader_health';
      await checkReaderHealth(pool);
    })().catch(error => {
      // Never log payloads, credentials, recipient addresses or provider response bodies.
      console.error('Notification worker tick failed; retrying on the next interval', { stage, ...errorIdentifier(error) });
    }).finally(() => { pending = undefined; });
  };
  const timer = setInterval(tick, config?.intervalMs ?? 60_000);
  timer.unref();
  tick();
  return { stop: async () => { stopped = true; clearInterval(timer); await pending; } };
}
