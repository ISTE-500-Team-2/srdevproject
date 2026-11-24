import { test } from 'node:test';
import assert from 'node:assert/strict';
import { generateKeyPairSync } from 'node:crypto';
import { readEmailProvider, readNotificationConfig, readSendGridWebhookKey } from '../src/notifications/config.js';

const base = { EMAIL_ENABLED: 'true', APP_ORIGIN: 'https://example.test' };

test('EMAIL_PROVIDER defaults to Brevo, so existing settings are unchanged', () => {
  assert.equal(readEmailProvider({}), 'brevo');
  assert.equal(readEmailProvider({ EMAIL_PROVIDER: '' }), 'brevo');
  assert.equal(readNotificationConfig({ ...base, BREVO_API_KEY: 'brevo-key' })?.provider, 'brevo');
  assert.equal(readNotificationConfig({ ...base, BREVO_API_KEY: 'brevo-key' })?.apiKey, 'brevo-key');
  // A SendGrid key alone is not enough while the provider is Brevo.
  assert.throws(() => readNotificationConfig({ ...base, SENDGRID_API_KEY: 'sg-key' }), /^Error: BREVO_API_KEY is required when EMAIL_ENABLED=true$/);
});

test('EMAIL_PROVIDER=sendgrid needs SENDGRID_API_KEY and not BREVO_API_KEY', () => {
  assert.throws(() => readNotificationConfig({ ...base, EMAIL_PROVIDER: 'sendgrid', BREVO_API_KEY: 'brevo-key' }),
    /SENDGRID_API_KEY is required when EMAIL_ENABLED=true and EMAIL_PROVIDER=sendgrid/);
  assert.throws(() => readNotificationConfig({ ...base, EMAIL_PROVIDER: 'sendgrid', SENDGRID_API_KEY: '  ' }), /SENDGRID_API_KEY/);
  const result = readNotificationConfig({ ...base, EMAIL_PROVIDER: ' SendGrid ', SENDGRID_API_KEY: 'sg-key' });
  assert.equal(result?.provider, 'sendgrid');
  assert.equal(result?.apiKey, 'sg-key');
  // Every other email setting is validated the same way.
  assert.throws(() => readNotificationConfig({ ...base, EMAIL_PROVIDER: 'sendgrid', SENDGRID_API_KEY: 'sg-key', APP_ORIGIN: 'http://example.test', NODE_ENV: 'production' }), /HTTPS/);
  assert.throws(() => readNotificationConfig({ ...base, EMAIL_PROVIDER: 'sendgrid', SENDGRID_API_KEY: 'sg-key', ENABLE_DEMO_LOGIN: 'true' }), /demo login/);
});

test('an unknown EMAIL_PROVIDER fails startup, even with email off', () => {
  for (const EMAIL_PROVIDER of ['sendgird', 'ses', 'mailgun'])
    assert.throws(() => readNotificationConfig({ EMAIL_PROVIDER }), /^Error: EMAIL_PROVIDER must be brevo or sendgrid$/);
});

test('SENDGRID_WEBHOOK_PUBLIC_KEY must be an ECDSA P-256 public key', () => {
  const p256 = generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
  const base64 = p256.publicKey.export({ format: 'der', type: 'spki' }).toString('base64');
  assert.equal(readSendGridWebhookKey(base64).asymmetricKeyDetails?.namedCurve, 'prime256v1');
  assert.equal(readSendGridWebhookKey(` ${base64}\n`).type, 'public');
  assert.equal(readSendGridWebhookKey(String(p256.publicKey.export({ format: 'pem', type: 'spki' }))).type, 'public');
  const other = generateKeyPairSync('ec', { namedCurve: 'secp384r1' }).publicKey.export({ format: 'der', type: 'spki' }).toString('base64');
  const rsa = generateKeyPairSync('rsa', { modulusLength: 2048 }).publicKey.export({ format: 'der', type: 'spki' }).toString('base64');
  const privatePem = String(p256.privateKey.export({ format: 'pem', type: 'pkcs8' }));
  for (const bad of ['not-a-key', other, rsa, privatePem, 'whsec_123'])
    assert.throws(() => readSendGridWebhookKey(bad), /SENDGRID_WEBHOOK_PUBLIC_KEY must be the ECDSA P-256 verification key/);
});
