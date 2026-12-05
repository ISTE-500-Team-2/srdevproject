/** Brevo: https://developers.brevo.com/reference/send-transac-email */
/**
 * 'account' is the provider refusing the studio's own account (a revoked or rotated key, a
 * server address the provider hasn't authorised, no credits) rather than this message: nothing was
 * accepted, and every other message would be refused the same way until someone fixes it.
 */
export type TransportFailure = 'transient' | 'permanent' | 'ambiguous' | 'account';
export class NotificationTransportError extends Error {
  constructor(public readonly classification: TransportFailure, public readonly status?: number,
    public readonly retryAfterMs?: number) {
    super(`Notification provider ${classification} failure${status ? ` (HTTP ${status})` : ''}`);
    this.name = 'NotificationTransportError';
  }
}
export interface TransportConfig {
  apiKey: string;
  senderEmail: string;
  senderName: string;
  replyToEmail: string;
  timeoutMs?: number;
}
/** The name this had when Brevo was the only provider. */
export type BrevoTransportConfig = TransportConfig;
export interface NotificationMessage {
  recipientEmail: string;
  recipientName?: string;
  subject: string;
  htmlContent: string;
  textContent: string;
  attachments?: Array<{ name: string; content: string }>;
}

/** What the outbox worker needs from an email provider. */
export interface NotificationTransport {
  send(message: NotificationMessage): Promise<{messageId: string}>;
}

/**
 * The guarantees every provider shares: incomplete or header-injecting input never sends, the
 * request can't outlive its timeout (even with a fetch that ignores abort), redirects fail,
 * response bodies are never kept, and any doubt after the request left is 'ambiguous'.
 */
async function providerRequest(
  config: TransportConfig, message: NotificationMessage, accountStatuses: readonly number[],
  request: (signal: AbortSignal) => Promise<Response>, accepted: (response: Response) => Promise<unknown>,
): Promise<{messageId: string}> {
  const c = config;
  if (![c.apiKey, c.senderEmail, c.senderName, c.replyToEmail, message.recipientEmail, message.subject].every(v => v?.trim()) ||
    [c.senderEmail, c.senderName, c.replyToEmail, message.recipientEmail, message.subject].some(v => /[\r\n]/.test(v)) ||
    !Number.isFinite(c.timeoutMs ?? 10_000) || (c.timeoutMs ?? 10_000) <= 0) {
    throw new NotificationTransportError('permanent');
  }
  const controller = new AbortController();
  let timer: ReturnType<typeof setTimeout> | undefined;
  // Race also bounds injected/buggy fetch implementations that ignore AbortSignal.
  const timeout = new Promise<never>((_, reject) => {
    timer = setTimeout(() => { controller.abort(); reject(new NotificationTransportError('ambiguous')); }, c.timeoutMs ?? 10_000);
  });
  const attempt = async (): Promise<{messageId: string}> => {
    const response = await request(controller.signal);
    if (!response.ok) {
      const retry = response.headers.get('retry-after');
      const retryMs = retry && /^\d+$/.test(retry) ? Number(retry) * 1000 :
        retry ? Math.max(0, Date.parse(retry) - Date.now()) : undefined;
      // Don't retain provider response bodies: errors may echo recipient/content/secrets.
      const classification = response.status === 429 ? 'transient' :
        response.status >= 500 || response.status === 408 ? 'ambiguous' :
        accountStatuses.includes(response.status) ? 'account' : 'permanent';
      throw new NotificationTransportError(classification, response.status,
        retryMs !== undefined && Number.isFinite(retryMs) ? retryMs : undefined);
    }
    const messageId = await accepted(response);
    if (typeof messageId !== 'string' || !messageId.trim() || messageId.length > 512 || /[\r\n]/.test(messageId)) {
      // Request may already have been accepted: do not automatically resend.
      throw new NotificationTransportError('ambiguous', response.status);
    }
    return { messageId };
  };
  try { return await Promise.race([attempt(), timeout]); }
  catch (error) {
    if (error instanceof NotificationTransportError) throw error;
    throw new NotificationTransportError('ambiguous');
  } finally { if (timer) clearTimeout(timer); }
}

export class BrevoTransport implements NotificationTransport {
  constructor(private readonly config: TransportConfig, private readonly fetchImpl: typeof fetch = fetch) {}

  async send(message: NotificationMessage): Promise<{messageId: string}> {
    const c = this.config;
    return providerRequest(c, message, [401, 402, 403], signal => this.fetchImpl('https://api.brevo.com/v3/smtp/email', {
      method: 'POST', redirect: 'error', signal,
      headers: { 'api-key': c.apiKey, 'content-type': 'application/json', accept: 'application/json' },
      body: JSON.stringify({
        sender: { email: c.senderEmail, name: c.senderName },
        replyTo: { email: c.replyToEmail, name: c.senderName },
        to: [{ email: message.recipientEmail, ...(message.recipientName ? { name: message.recipientName } : {}) }],
        subject: message.subject, htmlContent: message.htmlContent, textContent: message.textContent,
        ...(message.attachments?.length ? { attachment: message.attachments } : {}),
      }),
    }), async response => {
      const body: unknown = await response.json();
      return body && typeof body === 'object' && 'messageId' in body ? body.messageId : undefined;
    });
  }
}

/** SendGrid sets the part's Content-Type from this and refuses parameters (no '; charset='). */
const attachmentTypes: Record<string, string> = { txt: 'text/plain', pdf: 'application/pdf' };

/**
 * https://www.twilio.com/docs/sendgrid/api-reference/mail-send/mail-send
 * Acceptance is HTTP 202 with an empty body; the message ID comes back in X-Message-Id.
 * 401 is a bad or revoked key; 403 is a key without Mail Send permission or a sender that
 * isn't verified: either refuses every message, so both are the studio's account.
 */
export class SendGridTransport implements NotificationTransport {
  constructor(private readonly config: TransportConfig, private readonly fetchImpl: typeof fetch = fetch) {}

  async send(message: NotificationMessage): Promise<{messageId: string}> {
    const c = this.config;
    return providerRequest(c, message, [401, 403], signal => this.fetchImpl('https://api.sendgrid.com/v3/mail/send', {
      method: 'POST', redirect: 'error', signal,
      headers: { authorization: `Bearer ${c.apiKey}`, 'content-type': 'application/json', accept: 'application/json' },
      body: JSON.stringify({
        personalizations: [{ to: [{ email: message.recipientEmail, ...(message.recipientName ? { name: message.recipientName } : {}) }] }],
        from: { email: c.senderEmail, name: c.senderName },
        reply_to: { email: c.replyToEmail, name: c.senderName },
        subject: message.subject,
        // SendGrid requires text/plain first when both are present.
        content: [{ type: 'text/plain', value: message.textContent }, { type: 'text/html', value: message.htmlContent }],
        ...(message.attachments?.length ? { attachments: message.attachments.map(file => ({
          content: file.content, filename: file.name,
          type: attachmentTypes[file.name.split('.').pop()?.toLowerCase() ?? ''] ?? 'application/octet-stream',
          disposition: 'attachment',
        })) } : {}),
      }),
    }), async response => response.headers.get('x-message-id') ?? undefined);
  }
}
