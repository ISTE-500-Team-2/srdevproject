// Validates optional email delivery settings before background workers are started.

import { createPublicKey, type KeyObject } from 'node:crypto';

export type EmailProvider = 'brevo' | 'sendgrid';
export const emailProviderNames: Record<EmailProvider, string> = { brevo: 'Brevo', sendgrid: 'SendGrid' };

export interface NotificationConfig {
  /** Unset means Brevo, the original provider. */
  provider?: EmailProvider;
  /** The chosen provider's API key. */
  apiKey: string;
  senderEmail: string;
  senderName: string;
  replyToEmail: string;
  postalAddress: string;
  appOrigin: string;
  intervalMs: number;
}

/** EMAIL_PROVIDER: brevo (the default, so existing deployments are unchanged) or sendgrid. */
export function readEmailProvider(env: NodeJS.ProcessEnv = process.env): EmailProvider {
  const value = env.EMAIL_PROVIDER?.trim().toLowerCase() || 'brevo';
  if (value !== 'brevo' && value !== 'sendgrid') throw new Error('EMAIL_PROVIDER must be brevo or sendgrid');
  return value;
}

/** Explicit opt-in: tests and demo stacks never accidentally contact an email provider. */
export function readNotificationConfig(
  env: NodeJS.ProcessEnv = process.env,
): NotificationConfig | undefined {
  // A mistyped provider fails startup even with email off, before anyone turns it on.
  const provider = readEmailProvider(env);
  if (env.EMAIL_ENABLED !== 'true') return undefined;
  if (env.ENABLE_DEMO_LOGIN === 'true')
    throw new Error('Real email sending cannot be enabled with demo login');
  const apiKey = provider === 'sendgrid' ? env.SENDGRID_API_KEY : env.BREVO_API_KEY;
  if (!apiKey?.trim())
    throw new Error(provider === 'sendgrid' ? 'SENDGRID_API_KEY is required when EMAIL_ENABLED=true and EMAIL_PROVIDER=sendgrid'
      : 'BREVO_API_KEY is required when EMAIL_ENABLED=true');
  const origin = new URL(env.APP_ORIGIN ?? '');
  if (!['https:', 'http:'].includes(origin.protocol) || origin.username || origin.password)
    throw new Error('APP_ORIGIN must be an HTTP(S) application URL');
  if (env.NODE_ENV === 'production' && origin.protocol !== 'https:')
    throw new Error('Production email links require HTTPS APP_ORIGIN');
  const senderEmail = env.EMAIL_FROM ?? 'arborcollaboratory@yahoo.com';
  const replyToEmail = env.EMAIL_REPLY_TO ?? 'arborcollaboratory@yahoo.com';
  if (![senderEmail, replyToEmail].every(value => /^[^\s@<>]+@[^\s@<>]+\.[^\s@<>]+$/.test(value)))
    throw new Error('Invalid email sender or reply-to');
  const intervalMs = Number(env.EMAIL_WORKER_INTERVAL_MS ?? 60000);
  if (!Number.isSafeInteger(intervalMs) || intervalMs < 1000 || intervalMs > 3600000)
    throw new Error('Invalid EMAIL_WORKER_INTERVAL_MS');
  return {
    provider,
    apiKey,
    senderEmail,
    replyToEmail,
    senderName: env.EMAIL_FROM_NAME ?? 'The Crafty Studio',
    postalAddress: env.EMAIL_POSTAL_ADDRESS ?? '1449 Wiseburg Road, White Hall, Maryland 21161',
    appOrigin: origin.origin,
    intervalMs,
  };
}

/**
 * SENDGRID_WEBHOOK_PUBLIC_KEY: the verification key SendGrid shows for a signed Event Webhook,
 * base64 DER (SPKI) of an ECDSA P-256 key. A PEM copy of the same key is accepted too.
 */
export function readSendGridWebhookKey(value: string): KeyObject {
  const text = value.trim();
  let key: KeyObject | undefined;
  try {
    // Never accept a private key here, even though one would yield the right public key.
    if (!text.includes('PRIVATE')) key = text.includes('-----BEGIN') ? createPublicKey(text)
      : createPublicKey({ key: Buffer.from(text, 'base64'), format: 'der', type: 'spki' });
  } catch { /* not a key at all: reported below */ }
  if (!key || key.asymmetricKeyType !== 'ec' || key.asymmetricKeyDetails?.namedCurve !== 'prime256v1')
    throw new Error("SENDGRID_WEBHOOK_PUBLIC_KEY must be the ECDSA P-256 verification key from SendGrid's signed Event Webhook settings");
  return key;
}
