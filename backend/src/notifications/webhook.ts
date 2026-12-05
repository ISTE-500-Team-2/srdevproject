// Authenticates Brevo and SendGrid callbacks and records delivery events separately from the
// worker's send/acceptance result.

import { createHash, timingSafeEqual, verify } from 'node:crypto';
import type { Request, Response } from 'express';
import type { Pool } from 'pg';
import { AppError } from '../domain.js';
import { transaction } from '../db.js';
import { readSendGridWebhookKey } from './config.js';

interface DeliveryEvent { type: string; messageId: string; eventKey: string; occurredAt: Date }
/**
 * Events are stored under Brevo's names whichever provider reported them, because the delivery
 * metrics and the late-unsubscribe check in the worker read those names.
 */
async function recordDeliveryEvents(pool: Pool, events: DeliveryEvent[]) {
  if (!events.length) return;
  await transaction(pool,async db => {
    // Save even if the callback beats the send response/outbox update.
    await db.query(`INSERT INTO app_brevo_delivery_event(event_key,provider_message_id,event_type,occurred_at)
      SELECT * FROM unnest($1::text[],$2::text[],$3::text[],$4::timestamptz[]) ON CONFLICT(event_key) DO NOTHING`,
      [events.map(e => e.eventKey),events.map(e => e.messageId),events.map(e => e.type),events.map(e => e.occurredAt)]);
    const unsubscribed = events.filter(e => e.type==='unsubscribed').map(e => e.messageId);
    // Only confirmed account ownership can change preferences; staged registrations have no user ID,
    // and an email-change link goes to an address nobody has confirmed yet.
    if (unsubscribed.length) await db.query(`INSERT INTO app_notification_preferences(userid,enabled)
      SELECT DISTINCT userid,false FROM app_notification_outbox WHERE userid IS NOT NULL AND kind<>'email_change_confirmation'
        AND trim(both '<>' from provider_message_id)=ANY($1::text[])
      ON CONFLICT(userid) DO UPDATE SET enabled=false,updated_at=NOW()`,[unsubscribed]);
  });
}

const eventTypes = new Set(['request','delivered','hard_bounce','soft_bounce','blocked','spam','invalid_email','deferred','error','unsubscribed','opened','unique_opened','click','unique_proxy_open']);
/** Brevo supports bearer authorization on webhook callbacks. Never use URL secrets. */
export function brevoWebhook(pool: Pool, secret?: string) {
  return async (req: Request, res: Response) => {
    if (!secret) throw new AppError(503, 'WEBHOOK_DISABLED', 'Webhook not configured.');
    const expected = createHash('sha256').update(`Bearer ${secret}`).digest();
    const supplied = createHash('sha256').update(req.get('Authorization') ?? '').digest();
    if (!timingSafeEqual(expected, supplied)) throw new AppError(401,'UNAUTHORIZED','Invalid webhook authentication.');
    const batch: unknown[] = Array.isArray(req.body) ? req.body : [req.body];
    if (!batch.length || batch.length > 50) throw new AppError(400,'INVALID_WEBHOOK','Invalid event batch.');
    const events = batch.map(raw => {
      if (!raw || typeof raw !== 'object') throw new AppError(400,'INVALID_WEBHOOK','Invalid event.');
      const item = raw as Record<string,unknown>;
      const type = item.event;
      const message = item['message-id'];
      const timestamp = item.ts_event ?? item.ts;
      if (typeof type !== 'string' || !eventTypes.has(type) || typeof message !== 'string' || !message.trim() || message.length>512 || /[\r\n]/.test(message) || typeof timestamp !== 'number' || !Number.isFinite(timestamp) || timestamp<=0)
        throw new AppError(400,'INVALID_WEBHOOK','Invalid event fields.');
      const occurredAt = new Date(timestamp*1000);
      if (!Number.isFinite(occurredAt.getTime()) || occurredAt.getTime()>Date.now()+300_000) throw new AppError(400,'INVALID_WEBHOOK','Invalid event timestamp.');
      const messageId = message.replace(/^<|>$/g,'');
      const eventKey = createHash('sha256').update(JSON.stringify([messageId,type,timestamp])).digest('hex');
      return {type,messageId,eventKey,occurredAt};
    });
    await recordDeliveryEvents(pool, events);
    res.sendStatus(204);
  };
}

/** SendGrid's names, mapped to the Brevo ones they mean. Anything else (group_resubscribe, …) is ignored. */
function sendGridEventType(event: string, bounceType: unknown): string | undefined {
  switch (event) {
    case 'processed': return 'request';
    case 'delivered': return 'delivered';
    case 'deferred': return 'deferred';
    // A 'blocked' bounce is the receiving server refusing this message without a permanent
    // bounce. It still wasn't delivered, so it counts as failed, like Brevo's 'blocked'.
    case 'bounce': return bounceType === 'blocked' ? 'blocked' : 'hard_bounce';
    // SendGrid didn't send at all (suppressed or invalid address), as Brevo does with 'blocked'.
    case 'dropped': return 'blocked';
    case 'spamreport': return 'spam';
    case 'unsubscribe': case 'group_unsubscribe': return 'unsubscribed';
    case 'open': return 'opened';
    case 'click': return 'click';
    default: return undefined;
  }
}
// SendGrid retries a failed delivery for up to 24 hours, possibly with the original signature.
// Replaying an old batch is harmless: each event is stored once (sg_event_id).
const signatureWindowMs = 72 * 60 * 60_000;
/**
 * SendGrid's signed Event Webhook: an ECDSA P-256 signature over the timestamp header followed
 * by the exact body bytes, so this route needs the raw body.
 * https://www.twilio.com/docs/sendgrid/for-developers/tracking-events/getting-started-event-webhook-security-features
 */
export function sendgridWebhook(pool: Pool, publicKey?: string) {
  const key = publicKey ? readSendGridWebhookKey(publicKey) : undefined;
  return async (req: Request, res: Response) => {
    if (!key) throw new AppError(503, 'WEBHOOK_DISABLED', 'Webhook not configured.');
    const body = Buffer.isBuffer(req.body) ? req.body : Buffer.alloc(0);
    const signature = req.get('X-Twilio-Email-Event-Webhook-Signature') ?? '';
    const timestamp = req.get('X-Twilio-Email-Event-Webhook-Timestamp') ?? '';
    let valid = false;
    try {
      valid = /^\d{1,12}$/.test(timestamp) && /^[A-Za-z0-9+/]+={0,2}$/.test(signature) &&
        verify('sha256', Buffer.concat([Buffer.from(timestamp), body]), key, Buffer.from(signature, 'base64'));
    } catch { /* a malformed signature is just an invalid one */ }
    if (!valid) throw new AppError(401,'UNAUTHORIZED','Invalid webhook signature.');
    // A captured request replayed later still carries its old timestamp.
    const signedAt = Number(timestamp) * 1000;
    if (signedAt < Date.now() - signatureWindowMs || signedAt > Date.now() + 300_000)
      throw new AppError(401,'UNAUTHORIZED','Stale webhook timestamp.');
    let batch: unknown;
    try { batch = JSON.parse(body.toString('utf8')); } catch { batch = undefined; }
    if (!Array.isArray(batch)) throw new AppError(400,'INVALID_WEBHOOK','Invalid event batch.');
    const events = new Map<string, DeliveryEvent>();
    for (const raw of batch) {
      // The batch is signed by SendGrid, so an event this can't use is skipped rather than
      // refused: refusing would make SendGrid retry the whole batch for up to a day.
      if (!raw || typeof raw !== 'object') continue;
      const item = raw as Record<string,unknown>;
      const type = typeof item.event === 'string' ? sendGridEventType(item.event, item.type) : undefined;
      // sg_message_id starts with the X-Message-Id the send returned, then '.' and SendGrid's suffix.
      const messageId = typeof item.sg_message_id === 'string' ? item.sg_message_id.split('.')[0]! : '';
      const seconds = item.timestamp;
      if (!type || !messageId.trim() || messageId.length>512 || /[\r\n]/.test(messageId) ||
        typeof seconds !== 'number' || !Number.isFinite(seconds) || seconds<=0) continue;
      const occurredAt = new Date(seconds*1000);
      if (!Number.isFinite(occurredAt.getTime()) || occurredAt.getTime()>Date.now()+300_000) continue;
      // sg_event_id identifies an event across SendGrid's retries of the same batch.
      const id = typeof item.sg_event_id === 'string' && item.sg_event_id.trim() && item.sg_event_id.length<=512
        ? ['sendgrid',item.sg_event_id] : ['sendgrid',messageId,type,seconds];
      const eventKey = createHash('sha256').update(JSON.stringify(id)).digest('hex');
      events.set(eventKey, {type,messageId,eventKey,occurredAt});
    }
    await recordDeliveryEvents(pool, [...events.values()]);
    res.sendStatus(200);
  };
}
