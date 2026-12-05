import { test } from 'node:test';
import assert from 'node:assert/strict';
import { cleanEnv, testDbEnv } from './verify.mjs';

test('checks never inherit database, email, payment or signing settings', () => {
  const env = cleanEnv({ PATH: 'ok', HOME: 'h', PGHOST: 'prod', PGPASSWORD: 'x', DATABASE_URL: 'postgres://prod', BREVO_API_KEY: 'x',
    SENDGRID_API_KEY: 'x', EMAIL_ENABLED: 'true', JWT_SECRET_FILE: '/k', STRIPE_TEST_SECRET_KEY: 'x', ACCESS_CARD_HASH_KEY: 'x', NODE_ENV: 'production' });
  assert.deepEqual(env, { PATH: 'ok', HOME: 'h' });
});

test('the test database is loopback-only with its own port', () => {
  assert.deepEqual(testDbEnv(25436), { PGHOST: '127.0.0.1', PGPORT: '25436', PGUSER: 'postgres', PGDATABASE: 'postgres' });
});
