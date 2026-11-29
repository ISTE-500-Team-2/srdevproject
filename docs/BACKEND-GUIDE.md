# ARBOR Backend and Server Guide

**For:** developers and operators taking over the ARBOR backend  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Describes:** the code in this package (`VERSION.txt` gives the commit); RLES server facts checked November 23, 2026

The database itself is covered in [ARBOR Database Overview](SPONSOR-DATABASE-OVERVIEW.md). This guide covers what a developer or operator needs around it. Paths are relative to the repository root; `src/` means `backend/src/`.

## Contents

1. [Architecture](#1-architecture)
2. [Source layout](#2-source-layout)
3. [API organization](#3-api-organization)
4. [Authentication](#4-authentication)
5. [Permissions](#5-permissions)
6. [Readers and the Orange Pi gateway](#6-readers-and-the-orange-pi-gateway)
7. [Configuration](#7-configuration)
8. [Local installation](#8-local-installation)
9. [Testing and CI](#9-testing-and-ci)
10. [PostgreSQL](#10-postgresql)
11. [Stripe](#11-stripe)
12. [Email (Brevo or SendGrid)](#12-email-brevo-or-sendgrid)
13. [Production deployment (RLES server)](#13-production-deployment-rles-server)
14. [Sponsor hosting (AWS)](#14-sponsor-hosting-aws)
15. [Troubleshooting](#15-troubleshooting)

## 1. Architecture

```mermaid
flowchart TB
    Browser -->|HTTPS| Edge[Edge proxy]
    Edge --> App[ARBOR app<br/>Node + Express]
    App --> DB[(PostgreSQL 16)]
    App -->|test mode only| Stripe
    App -->|email API| Email[Brevo or SendGrid]
    Stripe -->|webhook| App
    Email -->|webhook| App
    Reader[NFC reader ESP32] -->|TLS + HMAC| Pi[Orange Pi gateway]
    Pi -->|HMAC-signed| App
```

| Piece | Details |
|---|---|
| Runtime | Node `>=24.22.1 <25`, TypeScript 6, ES modules (`backend/package.json`) |
| Web framework | Express 5 |
| Database driver | `pg` 8, one connection pool per process (`src/db.ts`) |
| Sign-in tokens | `jose` (HS256 JWT) and `bcryptjs` (cost 12) |
| Payments | `stripe` SDK, **test keys only** |
| Email | Brevo or SendGrid HTTP API, chosen by `EMAIL_PROVIDER` (`src/notifications/transport.ts`) |
| Frontend | React 19 + Vite 8, built to `frontend/dist` and served by the same Express process |
| Container | `Dockerfile`, image `node:24.22.1-bookworm-slim`, runs as user `node` on `0.0.0.0:8080` |

On the RLES server and the single-server setup, one process serves the API (`/api/...`) and the built website. On AWS the website is served from S3 through CloudFront and the app serves only `/api`. In development, Vite runs on port 5173 and forwards `/api` to the backend on 8080.

### Startup (`src/server.ts`)

1. `readConfig()` checks every environment setting and refuses to start on a bad value (`src/config.ts`).
2. Creates the database pool, runs a probe query and checks that `APP_TIME_ZONE` matches the database.
3. Starts the background jobs (table below).
4. Serves `frontend/dist` and the API on `HOST:PORT`.
5. On SIGINT/SIGTERM: stops accepting requests, stops jobs, closes the pool, exits within 10 seconds.

**Migrations do not run at startup.** They are a separate step (`npm run migrate`, see [PostgreSQL](#10-postgresql)).

### Request pipeline (`src/app.ts`, in order)

1. Audit context for the request (who made each database change).
2. `trust proxy` from `TRUST_PROXY`.
3. Compression, except for `/api/auth`, `/api/devices`, `/api/webhooks` and range requests.
4. Security headers: `nosniff`, `Referrer-Policy`, `frame-ancestors 'none'`, `X-Frame-Options: DENY`, HSTS when cookies are secure.
5. `Cache-Control: no-store` on all of `/api`.
6. Reader, gateway and webhook routes, mounted **before** JSON parsing because their signatures are checked over the raw body.
7. The rest of `/api`: unknown paths return 404 before sign-in checks, JSON body limit 96 kB, origin check, then the routes.
8. Built website files. Files with a content hash in their name are cached for a year; everything else is `no-cache`. Any other page path returns `index.html`.

### Background jobs

Each job runs inside the app process on a timer, one run at a time.

| Job | Every | File |
|---|---|---|
| Email outbox, expiry reminders, pending sign-up cleanup, reader health check | `EMAIL_WORKER_INTERVAL_MS` (default 60 s) | `src/notifications/runtime.ts` |
| Retire superseded policies | 15 s | `src/policyLifecycle.ts` |
| Equipment checkout reconciliation, day-pass refund retries | 15 s | `src/equipmentReconciliation.ts` |
| Studio hold reconciliation (does nothing without Stripe) | 60 s | `src/studios/holdReconciliation.ts` |
| Reader lease and event cleanup | 60 s | `src/readerLeaseCompaction.ts` |

More than one app container can point at the same database, for example during a blue/green switch. The email outbox and refund checks claim rows with `FOR UPDATE SKIP LOCKED`, and reader cleanup takes an advisory lock, so two copies don't do the same work.

## 2. Source layout

| Path | Contents |
|---|---|
| `backend/src/server.ts` | Entry point |
| `backend/src/app.ts` | Middleware, static files, error handler |
| `backend/src/routes.ts` | Central `/api` router |
| `backend/src/config.ts` | Environment settings and validation |
| `backend/src/db.ts` | Pool and transaction helper |
| `backend/src/controllers/` | Auth, Equipment, Member, NotificationPreferences, Reservation, Room, Staff, WaiverRecords |
| `backend/src/services/` | Business rules: access decisions, reservations, recovery, staff actions, waiver signing |
| `backend/src/models/` | SQL for users, sessions, permissions, equipment, reservations, rooms, staff (`models/staff/*`) |
| `backend/src/middleware/` | `auth.ts` (sign-in, CSRF, staff check, origin check, rate limits), `permissions.ts`, `knownRoutes.ts` |
| `backend/src/billing/` | Stripe memberships, day passes, equipment checkout, refunds, pricing |
| `backend/src/studios/` | Studio rentals, the Stripe client and the Stripe webhook |
| `backend/src/notifications/` | Brevo and SendGrid email, outbox worker, templates, webhooks |
| `backend/src/confirmation/` | Sign-up confirmation, password reset, email change |
| `backend/src/reports/`, `reports.ts` | Staff reports and CSV/PDF export |
| `backend/src/scripts/` | `migrate`, `online-migrations`, `verify-migrations`, `seed-demo`, `init-demo`, `configure-mvp-catalog`, `backup-environment`, `environment-inventory` |
| `backend/src/*.ts` (other) | Feature modules that each export their own router: `deviceAccess`, `readerSetup`, `readerHealth`, `readerManagement`, `accessCards`, `trainingClasses`, `classManagement`, `certifications`, `minorSupervision`, `serviceNotices`, `accountMode`, `equipmentManagement` (`readerRegistry` and `policyLifecycle` are helpers with no router) |
| `backend/test/` | Unit and integration tests |
| `database/migrations/` | Versioned SQL migrations (79 files) |
| `ddl/` | Original schema and sample-data scripts (see [PostgreSQL](#10-postgresql)) |
| `deploy/` | Production release tooling (Python), the AWS setup (`deploy/aws/`) and the Orange Pi reader code (`deploy/reader/`) |
| `docs/hosting/` | Sponsor self-hosting template |

The older controllers → services → models layering ([MVC.md](MVC.md)) still holds for the original features. Newer features live in single modules that define their own router and run SQL directly (for example `trainingClasses.ts`, `billing/routes.ts`). [MVC.md](MVC.md) is out of date: it lists only four controllers and calls payments, email, password reset and readers "not implemented".

## 3. API organization

Everything is under `/api`. Mounting order in `src/routes.ts`: public routes, then the sign-in requirement for everything after, then member routes, then `/admin` (staff only), then staff routers.

| Path | File | Purpose | Who can call |
|---|---|---|---|
| `GET /health` | `routes.ts` | Database ping | Anyone |
| `GET /config` | `routes.ts` | Demo-login flag and time zone | Anyone |
| `/auth/login`, `register`, `confirm`, `confirmation`, `password-reset`, `password-reset/check`, `password-reset/confirm`, `email-change/confirm`, `csrf`, `refresh` | `controllers/AuthController.ts` | Sign-in, sign-up, recovery | Anyone (rate-limited) |
| `/auth/demo` | same | Demo sign-in, only when `ENABLE_DEMO_LOGIN=true` | Anyone |
| `GET /auth/session`, `POST /auth/logout` | same | Current session, sign-out | Member |
| `GET /equipment-images/:version`, `/class-images/:version` | `routes.ts` | Images | Anyone |
| `/equipment`, `/rooms`, `/reservations…` | controllers | Catalog and own bookings | Member |
| `/me/*`, `/plans`, `/studio/contact` | controllers | Profile, password, email, photo, waivers, certifications, check-ins, notifications, memberships, payments | Member |
| `/me/billing/*` | `billing/routes.ts` | Checkout and cancel | Member |
| `/billing-management/*` | `billing/routes.ts` | Refunds, invoices, pricing | Staff (pricing: admin) |
| `/studios`, `/studio-rentals*`, `/studio-management/rentals` | `studios/routes.ts` | Studio rentals | Member / staff |
| `/classes*` | `trainingClasses.ts`, `classManagement.ts` | Class list and sign-up; staff create, cancel, catalog | Member / staff |
| `/training/*` | `certifications.ts` | Certification management | Staff, instructor, admin |
| `/me/supervision`, `/me/minors*`, `/me/sponsor-requests*` | `minorSupervision.ts` | Minor and sponsor links | Member / staff |
| `/admin/*` (plans, users, roles, entitlements, payments, reservations, audit, compliance, policies) | `routes.ts`, `StaffController.ts` | Staff workspace | Staff + permission |
| `/admin/equipment*` | `equipmentManagement.ts` | Equipment management | Staff |
| `/admin/account-mode`, `/admin/account-mode/end` | `accountMode.ts` | Staff acting inside a member's account | Staff |
| `/admin/reports`, `/admin/reports/export` | `reports.ts` | Reports | Staff (`audit:read`) |
| `/admin/service-notices*` | `serviceNotices.ts` | Read: staff. Send/resolve: admin | Staff / admin |
| `/admin/access/*`, `/admin/users/:id/access-readiness` | `readerManagement.ts`, `accessCards.ts`, `readerHealth.ts`, `readerSetup.ts`, `deviceAccess.ts` | Readers, cards, overrides, reader health, reader setup | Staff; adding/enabling/setting up readers needs `reader:update` (admin) |
| `POST /devices/decision` | `deviceAccess.ts` | Card tap or heartbeat from a reader | Reader (HMAC) |
| `POST /devices/setup/poll` | `readerSetup.ts` | Setup gateway poll | Orange Pi (HMAC) |
| `POST /webhooks/stripe-studios` | `studios/routes.ts` | The only Stripe webhook; passes events to studio, membership, pass and equipment billing | Stripe signature |
| `POST /webhooks/brevo` | `notifications/webhook.ts` | Email delivery events; `unsubscribed` turns notifications off | Bearer `BREVO_WEBHOOK_TOKEN` |
| `POST /webhooks/sendgrid` | `notifications/webhook.ts` | SendGrid delivery events, stored as the Brevo ones; `unsubscribe`/`group_unsubscribe` turn notifications off | SendGrid signature, `SENDGRID_WEBHOOK_PUBLIC_KEY` |

### Conventions

- **Success:** `{ "data": ... }`, or `204` with no body. The Stripe webhook returns `{ "received": true }`.
- **Errors:** `{ "error": { "code", "message", "field"? } }`, built from `AppError(status, code, message, field?)` (`src/domain.ts`). Database errors are mapped in `src/app.ts`:

  | Database error | Response |
  |---|---|
  | Unique violation (23505) | 409 `ALREADY_EXISTS` |
  | Exclusion violation (23P01) | 409 `RESERVATION_CONFLICT` or `RESERVATION_COOLDOWN` |
  | Data error (22xxx) | 400 `INVALID_INPUT` |
  | Bad or oversized JSON | 400 / 413 |
  | Anything else | 500 `INTERNAL_ERROR`, logged without request bodies |

- **Validation:** hand-written field helpers in `src/domain.ts` (`textField`, `emailField`, `passwordField`, `positiveId`, `reservationWindow`, ...) using the `validator` package. No schema library.
- **Origin check:** every non-GET request must have an allowed `Origin`, must not be `Sec-Fetch-Site: cross-site`, must be `application/json` (else 415) and must have an object body. Allowed origins are `APP_ORIGIN`, or localhost on `PORT` and 5173 in development.
- **CORS:** none. The site is same-origin only.
- **CSRF:** every state-changing route checks the `X-CSRF-Token` header against the session's token (`requireCsrf`).
- **Rate limits:** in-process memory, per IP address (an IPv6 /56 counts as one). Limits reset when the process restarts and are not shared between containers.

  | Route | Limit per 15 minutes |
  |---|---|
  | Sign-in | 10 failures per account per address, 30 per address, 100 per account across all addresses |
  | Sign-up | 30 per address |
  | Token refresh | 120 failures per minute |
  | Profile changes | 60 per account |

- **Duplicate requests:** Stripe calls send Stripe idempotency keys. Staff issuance takes a `requestId` stored in `app_issuance_request`. Readers send a unique `eventId` per tap.
- **Staff acting as a member:** staff writes must carry `X-Account-Subject` (the frontend adds it).
- There is no request-ID header.

## 4. Authentication

### Sign-up

1. `POST /api/auth/register` returns **202** with `confirmationRequired: true`. No account exists yet; the details wait in `app_pending_registration` for 24 hours.
2. The confirmation email links to the site. `POST /api/auth/confirm` with the token **and** the password creates the account and signs the person in.

New accounts cannot sign in until the email is confirmed, so working email (Brevo or SendGrid) is required for public sign-up.

### Sign-in

`POST /api/auth/login` with `{ email, password, remember }`:

- Unknown, unconfirmed and real accounts all do exactly one password-hash comparison, so response time doesn't reveal which accounts exist.
- The account must be confirmed, `active`, and not blocked from access.
- Old `scrypt$` password hashes are accepted once and upgraded to bcrypt.
- Returns `{ user, csrfToken, accessToken, expiresIn }` and sets the refresh cookie.

### Tokens

| | Access token | Refresh token |
|---|---|---|
| Form | JWT, HS256 | Random value, stored as SHA-256 in `app_refresh_token` |
| Where | `Authorization: Bearer`; kept in page memory only | Cookie `arbor_refresh`: `HttpOnly`, `SameSite=Lax`, `Path=/api`, `Secure` in production |
| Lifetime | `JWT_ACCESS_SECONDS`, default 900 (max 3600) | `JWT_REFRESH_SECONDS`, default 30 days (max 90) with "remember me"; 12 hours without |

- JWT claims: `sub`, `role`, `roles`, `jti`, `iss=arbor-collaboratory`, `aud=arbor-collaboratory-api`, `iat`, `nbf`, `exp`. Verification pins the algorithm and requires every claim (`src/jwt.ts`).
- Signing key: `JWT_SECRET_FILE` in production (at least 32 bytes). In development `npm run dev` uses `.local/demo-jwt.key` (`dev:email`: `.local/email-jwt.key`) at the repository root, created automatically (`src/jwtKey.ts`).
- A token is only accepted if its session row exists and its refresh family is not revoked (`src/models/SessionModel.ts`). The user is reloaded from the database on every request; suspended accounts are refused immediately.
- **Refresh:** `POST /api/auth/refresh` with the cookie and `X-CSRF-Token` rotates both tokens. Reusing an old refresh token within 15 seconds is allowed (parallel tabs). Reuse after that revokes the whole family. The frontend coordinates refreshes across tabs with a browser lock (`frontend/src/lib/api.ts`).
- **Sign-out** revokes the family and clears the cookie.
- **Password change or reset** revokes every sign-in for that account.

### Recovery

- **Password reset:** single-use token, 30 minutes, stored as a hash; at most one request per minute per account. Admins can send a reset for someone else.
- **Email change and confirmation:** 24-hour tokens.
- **Passwords:** bcrypt cost 12; passwords over 72 bytes are refused rather than cut short (`src/passwords.ts`).
- **No account lockout table.** Only the in-memory rate limits above. Someone with many IP addresses can keep one account locked out of sign-in for 15 minutes at a time (noted in `src/routes.ts`).

[JWT-AUTH.md](JWT-AUTH.md) is partly out of date: it says sign-up returns tokens, and that password recovery is future work. Both have changed.

## 5. Permissions

### Roles

| Role | Notes |
|---|---|
| `admin` | Passes every permission check |
| `staff` | Staff workspace, with the permissions granted to the role |
| `instructor` | Training and certification work; can never create reservations |
| `member`, `student` | Member pages |
| `subscriber`, `day_pass` | Set automatically by purchases; grant nothing on their own |

### How checks work

- **Server side is the only real check.** `requireUser` (`src/middleware/auth.ts`) loads the person's current roles from the database on every request. Role claims in the JWT are never used for decisions.
- `requireStaff` needs `staff` or `admin`. It guards all of `/admin` and some routes in the classes, billing and minor-supervision modules.
- `requirePermission(resource, action, scope)` (`src/middleware/permissions.ts`) looks up `role` → `role_permission` → `permission` for the person's roles. An explicit deny beats any grant. `own` scope also checks the record belongs to the person.
- Non-admins can never change `role`, `permission`, `role_permission` or `user_role`. That makes role assignment and pricing admin-only in practice (`src/auth.ts`).
- Some admin checks are inside services: sending service notices, admin password resets, waiver copies, reader configuration.
- `reader:update` is admin-only (migration `059`). Staff can still turn a reader off.
- **Account mode:** staff can open a member's account to help them. Writes are limited to an allowlist and every open/close is audited (`src/accountMode.ts`).
- **Frontend:** `RequireUser` and `RequireStaff` in `frontend/src/components/RouteGuards.tsx` only decide what the UI shows. The server enforces everything.

`requireAdmin` and `requireOwnershipOrAdmin` in `src/auth.ts` are unused.

[rbac.md](rbac.md) is accurate except that it describes studio routes as not yet using the permission middleware; they do.

## 6. Readers and the Orange Pi gateway

Hardware, wiring and gateway setup are in the [Hardware Guide](HARDWARE-GUIDE.md). This section covers what the backend expects.

### Card taps and heartbeats: `POST /api/devices/decision`

| Header | Value |
|---|---|
| `X-Reader-ID` | Reader ID, `[a-zA-Z0-9_-]{1,64}` |
| `X-Reader-Timestamp` | Milliseconds since 1970, within 15 seconds of server time |
| `X-Reader-Signature` | Hex `HMAC-SHA256(readerSecret, timestamp + "\n" + rawBody)` |

- Body limit 2 kB. Every request carries an `eventId` UUID; a repeated tap `eventId` is refused with 409 `REPLAYED_EVENT`.
- Reader secrets are stored encrypted (AES-256-GCM, key derived from `ACCESS_CARD_HASH_KEY`). Card UIDs are stored only as an HMAC plus the last four characters (`src/readerRegistry.ts`).
- A decision must finish within 1.8 seconds; otherwise the answer is `allowed: false`, `VERIFICATION_TIMEOUT`.
- A heartbeat (`{ "action": "heartbeat", "health": ... }`) marks the reader seen. A reader shows online if heard from within 45 seconds.
- The reply is plain JSON and is not signed by the server. The Orange Pi signs its own reply to the reader.

### Reader setup: `POST /api/devices/setup/poll`

- Signed the same way with `X-Gateway-ID`, `X-Gateway-Timestamp`, `X-Gateway-Signature`, using the gateway secret from `ACCESS_SETUP_GATEWAYS_JSON`.
- Each poll must have a newer timestamp and a new report ID than the last (409 `REPLAYED_REPORT` otherwise).
- A setup job finishes only after the new reader's own key has sent a heartbeat and the Pi reports the NFC chip ready.

## 7. Configuration

All settings come from environment variables. The backend does not read `.env` files itself; the dev launcher or the compose file supplies them. `readConfig()` checks them at startup and refuses to start on a bad value.

### Core

| Variable | Required | Default | Purpose |
|---|---|---|---|
| `NODE_ENV` | | | `production` turns on secure cookies, forbids demo login, and requires `APP_ORIGIN` and `JWT_SECRET_FILE` |
| `PORT` | | `8080` | HTTP port |
| `HOST` | | `127.0.0.1` | Bind address (the image sets `0.0.0.0`) |
| `APP_ORIGIN` | Production, and whenever Stripe or email is on | localhost on `PORT` and 5173 | Allowed origin; base URL for email links and Stripe return links. Must be HTTPS for production email |
| `APP_TIME_ZONE` | | `America/New_York` | IANA zone; PostgreSQL must also accept it |
| `TRUST_PROXY` | | not trusted | Hop count (1–10) or a list of addresses/subnets. Set it behind a proxy so rate limits see real client addresses |
| `ENABLE_DEMO_LOGIN` | | off | One-click demo accounts. Only `true` turns it on. Not allowed in production or with email on |
| `STUDIO_CONTACT_EMAIL`, `STUDIO_CONTACT_PHONE` | | built-in default email / none | Contact details shown to members |

### Secrets and keys

| Variable | Required | Purpose |
|---|---|---|
| `JWT_SECRET_FILE` | Production | Path to the signing key file, at least 32 bytes. Replacing it signs everyone out |
| `JWT_DEV_KEY_FILE` | | Development key path (`npm run dev` sets `.local/demo-jwt.key`, `dev:email` `.local/email-jwt.key`; created automatically) |
| `JWT_ACCESS_SECONDS`, `JWT_REFRESH_SECONDS` | | Token lifetimes (section 4) |

Only the JWT key has a `_FILE` form. The database URL, Stripe keys and email keys are plain environment values, so keep the env file readable only by its owner.

### Database

| Variable | Default | Purpose |
|---|---|---|
| `DATABASE_URL` | | Connection string. If unset, the standard `PGHOST`, `PGPORT`, `PGUSER`, `PGPASSWORD`, `PGDATABASE` are used |
| `ARBOR_DB_POOL_MAX` | `10` | Connections per app process (1–30) |

### Stripe (section 11)

| Variable | Purpose |
|---|---|
| `STRIPE_TEST_SECRET_KEY` | Must start `sk_test_` or `rk_test_`. Unset means payments are off |
| `STRIPE_STUDIO_WEBHOOK_SECRET` | `whsec_...`; required when a key is set |

### Email (section 12)

| Variable | Default | Purpose |
|---|---|---|
| `EMAIL_ENABLED` | off | Only `true` turns it on |
| `EMAIL_PROVIDER` | `brevo` | `brevo` or `sendgrid` |
| `BREVO_API_KEY` | | Required when email is on with Brevo |
| `SENDGRID_API_KEY` | | Required when email is on with SendGrid |
| `EMAIL_FROM`, `EMAIL_REPLY_TO`, `EMAIL_FROM_NAME`, `EMAIL_POSTAL_ADDRESS` | built-in studio defaults | Sender details and footer address |
| `EMAIL_WORKER_INTERVAL_MS` | `60000` | How often the email worker runs (1 s to 1 h) |
| `BREVO_WEBHOOK_TOKEN` | | At least 32 characters. Unset means the Brevo webhook returns 503 |
| `SENDGRID_WEBHOOK_PUBLIC_KEY` | | SendGrid's signed Event Webhook verification key. Unset means the SendGrid webhook returns 503 |

### Readers (section 6)

| Variable | Purpose |
|---|---|
| `ACCESS_CARD_HASH_KEY` | At least 32 characters. Hashes card UIDs and encrypts reader secrets. Changing it breaks every enrolled card and reader |
| `ACCESS_READERS_JSON` | Legacy list of readers with secrets (up to 100). New readers are added through the website instead |
| `ACCESS_SETUP_GATEWAYS_JSON` | `[{id, name, secret}]` for each Orange Pi setup gateway (up to 20) |

Reader access is off when both `ACCESS_CARD_HASH_KEY` and `ACCESS_READERS_JSON` are unset.

### Example and compose files

| File | Use |
|---|---|
| `.env.example` | Copy to `.env.local` for local email and Stripe test settings |
| `docs/hosting/sponsor.env.example` | Copy to `.env.sponsor` for a sponsor installation |
| `compose.dev.yml` | Local PostgreSQL only; started by `npm run dev` |
| `compose.mvc.yml` | Self-contained Docker demo: database on 127.0.0.1:25432, app on 127.0.0.1:8081, demo login on |
| `compose.preview.yml` | Adds a hot-reloading Vite container on top of `compose.mvc.yml` |
| `deploy/compose.release.yml` | Production app container on the RLES server (section 13) |
| `docs/hosting/compose.yml` | Sponsor stack: PostgreSQL, app and Caddy (section 14) |

`.gitignore` excludes `.env*` (except `.env.example`), `*.local.env`, `.local/` and `.sponsor-secrets/`.

## 8. Local installation

**Needs:** Node 24.22.1 or newer in the 24 line (`.nvmrc`), Docker with Compose v2, and ports 8080 and 5173 free.

```sh
nvm install && nvm use
npm run dev
```

`npm run dev` (`scripts/dev.mjs`):

1. Checks the Node version, the two ports and Docker.
2. Runs `npm ci` in `backend/` and `frontend/` when the lockfiles or Node version changed.
3. Starts PostgreSQL 16.14 in Docker (`compose.dev.yml`).
4. Creates the base schema on an empty database, runs every migration and loads demo data (`backend/src/scripts/init-demo.ts`).
5. Starts the backend on 8080 (auto-restarts on change) and Vite on 5173.

Open http://localhost:5173. Stopping either process stops both.

| | `npm run dev` | `npm run dev:email` |
|---|---|---|
| Database | `arbor_mvc_dev` on port 25434 | `arbor_email_mvc_dev` on port 25435 |
| Demo login buttons | On | Off |
| Email | Off | On; needs `BREVO_API_KEY` (or `SENDGRID_API_KEY` with `EMAIL_PROVIDER=sendgrid`) in `.env.local` |
| Stripe | From `.env.local` if present | From `.env.local` if present |

**Demo data:** `demo.member@collaboratory.invalid` (Jordan Demo) and `demo.admin@collaboratory.invalid` (Alex Demo), used through the demo buttons; nine machines, two rooms, waivers, a Monthly plan and a Day pass. The accounts in [sample-data-login.md](sample-data-login.md) come from the legacy `ddl/collaboratory-insert.sql` and are **not** loaded by `npm run dev`.

**Docker-only alternative:** `docker compose -f compose.mvc.yml up --build --wait`, then open http://localhost:8081.

**Do not** fix local problems with `docker compose down -v`, reseeding, or the legacy DDL scripts; they delete data.

## 9. Testing and CI

### Running tests

**One command for CI's checks:** `npm run verify` (needs Docker; `-- --quick` skips Docker, `-- --full` adds the reader, Docker image and AWS checks). It starts and removes its own test database. See [GET-STARTED.md §4](GET-STARTED.md#4-check-your-work). The table below is for running one suite on its own.

| Suite | Command | Needs |
|---|---|---|
| Backend unit (45 files) | `npm test --prefix backend` | Nothing |
| Backend build + types + unit | `npm run check --prefix backend` | Nothing |
| Backend integration (110 files) | `npm run test:db` starts a throwaway database and prints the `PG*` settings; then `npm run test:integration --prefix backend` with those settings | PostgreSQL that allows `CREATE DATABASE` |
| Frontend unit (127 files) + build | `npm run check --prefix frontend` | Nothing |
| Frontend integration (16 files) | Same `PG*` variables, then `npm run test:integration --prefix frontend` | PostgreSQL and `backend/node_modules` |
| Deploy tooling | `python3 deploy/test_<name>.py`; `node --test deploy/rles-edge.test.mjs` | Python 3 |
| Orange Pi reader code | In a virtualenv: `pip install -r deploy/reader/setup-requirements.txt`, then `python -m unittest discover -s deploy/reader` | Python 3 |
| Load (smoke) | `npm run test:load --prefix backend -- --profile smoke` | PostgreSQL |

- Integration tests create a throwaway database (`..._mvc_test`) per suite and drop it afterwards. They refuse to run if `DATABASE_URL` is set, so they can't hit a shared database by mistake.
- Stripe is never called in tests. Webhooks are signed with Stripe's test helper (`backend/test/helpers/stripeFixtures.ts`).
- `npm run test:db` listens on 127.0.0.1:25436; set `ARBOR_TEST_DB_PORT` to change it.

### CI workflows (`.github/workflows/`)

| Workflow | Runs on | What it does |
|---|---|---|
| `mvc-verify.yml` | Pull requests touching app, database or deploy code; pushes to `main` | Three lanes, each with its own PostgreSQL 16.14: **backend** (check, integration, load smoke, deploy tests), **frontend** (check, integration), **deployment** (reader tests, edge proxy, the AWS tool tests, the `deploy/test_*.py` release tests except `test_auto_release_checks.py`, shellcheck and cfn-lint, Docker build, container restart test). The final **`verify`** job passes only if all three pass |
| `dev-setup.yml` | Every pull request; pushes to `main` | `npm run dev` launcher tests on Ubuntu, Windows and macOS |
| `sponsor-hosting.yml` | Pull requests touching docs or app code; pushes to `main` | Rehearses the sponsor installation (`docs/hosting/verify-ci.sh`) |
| `sql-verify.yml` | Changes to `ddl/` | Applies the legacy DDL scripts and checks table, key and row counts |
| `load-test.yml` | Manual | Longer load profiles |
| `release.yml` | Manual | Builds the image and deploys over SSH (section 13) |

**Release gate:** the production deployer only releases a `main` commit whose `verify`, `sponsor-rehearsal`, `launcher-docker` and three `launcher-unit` checks all passed (section 13).

## 10. PostgreSQL

Read the [Database Overview](SPONSOR-DATABASE-OVERVIEW.md) first for what the tables hold. This section is what a developer needs on top of it.

- **Version:** `postgres:16.14-bookworm`, pinned by digest in every compose file and CI job.
- **Pool:** `src/db.ts`. 10 connections by default, 5 s connect timeout, 30 s idle timeout, **10 s statement timeout**. A dropped connection logs `Database connection lost` and is replaced; the request in progress fails.
- **Transactions:** `transaction(pool, work)` in `src/db.ts` runs `BEGIN`, sets `app.actor_id` for the audit triggers, runs the work, then `COMMIT`, or `ROLLBACK` on any error. Pass the transaction client down to models. Transactions that call Stripe use `providerTransaction` instead (section 11).
- **Startup check:** the server won't start until `SELECT 1 FROM app_session` works, so the database must be migrated first.
- **Schema:** everything is in `public`. Every app table refuses `TRUNCATE`; clean up with `DELETE`.

### Migrations

```sh
npm run migrate --prefix backend                 # development
node backend/dist/scripts/migrate.js             # from a built image
node backend/dist/scripts/verify-migrations.js   # read-only: fails if any migration is pending
```

- Files in `database/migrations/` run in **alphabetical filename order**. Some numbers are reused (four `010_` files, three `044_`) and `008`, `025` are missing. **Name a new migration so it sorts after every existing file** (the latest is `062_purchase_roles.sql`).
- Each applied file's SHA-256 is recorded in `app_migration`. Editing an applied file stops the runner with `Migration checksum mismatch: <name>`. Restore the file and add a new migration instead.
- All pending files run in one transaction under an advisory lock. From migration `045` on, a 250 ms lock timeout applies so a migration fails quickly instead of blocking the live site; if it fails with a lock timeout, retry when the site is quiet.
- After the commit, a second phase builds some indexes with `CREATE INDEX CONCURRENTLY`. It is safe to re-run (`migrate.js --finish-online`).
- **Migrations never run automatically in production.** The release tooling only runs `verify-migrations` and refuses to deploy (`Reviewed migration is required before rollout: <name>`) until someone has run them by hand (section 13).

### Legacy `ddl/` scripts

| File | What it does |
|---|---|
| `collaboratory-create.sql` | `DROP DATABASE IF EXISTS` then creates it |
| `collaboratory-db-create.sql` | `DROP TABLE ... CASCADE` on 17 tables, then the base schema |
| `collaboratory-insert.sql` | Loads synthetic sample users and data |

`collaboratory-db-create.sql` is the base for a brand-new database and is applied automatically by `init-demo` and `arbor.sh initialize-new`, which both check the database is empty first. **Never run these scripts on a shared or production database.**

### Other database scripts

| Script | Purpose |
|---|---|
| `backend/src/scripts/seed-demo.ts` | Demo data; only runs on databases named `*_mvc_dev` / `*_mvc_test` |
| `backend/src/scripts/configure-mvp-catalog.ts` | Operator catalog setup; dry run unless `--apply --actor-id N` |
| `backend/src/scripts/environment-inventory.ts` | Read-only snapshot of an environment, to compare two |
| `backend/src/scripts/backup-environment.ts` | Turns `DATABASE_URL` into `PG*` variables for `pg_dump` |
| `database/fixes/*.sql` | One-off repairs (sample passwords, day-pass rollback listing) |

## 11. Stripe

**Stripe runs in test mode only in this release.** Live keys are refused three times over: at startup (`Studio checkout only accepts a Stripe test key`), in the client constructor, and on every Stripe object received (`livemode` → `LIVE_PAYMENT_FORBIDDEN`). Checkout only offers cards. Moving to live payments is a code change, not a configuration change.

### Where it is used

| Feature | Stripe object | Code |
|---|---|---|
| Memberships | Subscription Checkout; customer portal for card changes; staff invoice refunds | `src/billing/service.ts` |
| Day passes | One-time Checkout; refunds with automatic retries | `src/billing/passes.ts` |
| Equipment bookings | One-time Checkout with a 31-minute hold; staff refunds | `src/billing/equipment.ts` |
| Studio rentals | Checkout and refunds | `src/studios/stripe.ts`, `src/studios/service.ts` |

Member routes: `/api/me/billing/checkout`, `/api/me/billing/passes/checkout`, `.../cancel`, `.../portal`. Staff refunds: `/api/billing-management/{invoices|passes|equipment}/:id/refund`.

### Webhook

- **One endpoint for everything:** `POST /api/webhooks/stripe-studios`. The name is historical.
- Signature checked with `STRIPE_STUDIO_WEBHOOK_SECRET` over the raw body. A bad signature returns 400 `INVALID_SIGNATURE` and is logged to `app_payment_security_event` (at most once per 10 minutes).
- Each event is passed to the studio, membership, pass and equipment handlers in turn. If any fails, Stripe gets an error and retries the event later.
- **Subscribe the endpoint to:** `checkout.session.completed`, `.expired`, `.async_payment_succeeded`, `.async_payment_failed`; `customer.subscription.created`, `.updated`, `.deleted`; `invoice.paid`, `.payment_failed`, `.upcoming`; `refund.created`, `.updated`, `.failed`.

### Duplicate and retry safety

- **Incoming events:** studio, membership and pass events are recorded by event ID (`app_studio_stripe_event`, `app_membership_stripe_event`, `app_pass_stripe_event`), so a repeated event is skipped. Equipment instead re-reads the session from Stripe under a row lock; applying the same state twice changes nothing.
- **Outgoing calls:** carry Stripe idempotency keys (`studio-checkout:<id>:<expiry>`, `equipment-refund:<id>`, ...).
- **Concurrency cap:** at most a third of the database pool may wait on Stripe at once. Extra requests wait up to 15 s, then get 503 `PAYMENTS_BUSY` (`src/billing/providerGate.ts`).

### Background reconciliation

| What | Schedule |
|---|---|
| Unpaid equipment holds that never reached Checkout | Released every 15 s, even without Stripe |
| Expired equipment Checkouts, studio holds | Re-checked with Stripe; after a failure, wait doubles from 1 minute to 1 hour |
| Day-pass refunds | Retried every minute for the first hour, every 15 minutes to 6 hours, then hourly; escalated to staff (`refund_needs_review`) when the window ends |
| Refunds Stripe can't match automatically | Flagged to staff: 409 `RECONCILE_REQUIRED` / `REFUND_RECONCILE` |

### Without Stripe

The site runs normally. Checkout, portal and refund calls return 503 `PAYMENTS_UNAVAILABLE` with a message telling the member to contact staff, and `GET /api/me/billing` reports `enabled: false`. Staff can still record payments taken at the front desk. A recorded payment documents money taken outside the app; it is not proof a card was charged.

### Local testing

```sh
stripe listen --forward-to localhost:8080/api/webhooks/stripe-studios
```

Put the printed `whsec_...` and a test key in `.env.local`, then run `npm run dev`. Requirements and history: [stripe-requirements.md](stripe-requirements.md). [equipment-payments.md](equipment-payments.md) still says equipment refunds are out of scope; staff refunds now exist.

## 12. Email (Brevo or SendGrid)

- Sends through Brevo's HTTP API, or SendGrid's with `EMAIL_PROVIDER=sendgrid`. Messages are queued in `app_notification_outbox` and sent by the background worker (up to 5 attempts each).
- With email off, the startup log says `Email delivery: OFF (signup confirmation cannot be delivered)`. **New sign-ups need email to work.**
- If Brevo refuses the account (bad key, IP not authorised, no credits), the log says so and emails stay queued until it is fixed.
- Brevo accepting a message does not prove delivery. Delivery status is in the `app_notification_delivery_status` view, updated by the Brevo or SendGrid webhook.
- Details: [EMAIL-NOTIFICATIONS.md](EMAIL-NOTIFICATIONS.md).

## 13. Production deployment (RLES server)

Production is the RIT RLES virtual machine behind https://collaboratory.webdev.gccis.rit.edu. Facts below were checked on the server on November 23, 2026.

### Getting in

- SSH as `student` through a reverse tunnel: the VM runs `arbor-rles-setup-tunnel.service` (`ssh -R r9382:22:localhost:22 serveo.net`), so you connect with `ssh -J serveo.net student@r9382` and the team's ARBOR RLES key. Use an SSH config entry with `ProxyJump`; `-o` options don't reach the jump host.
- If serveo.net or that service is down, there is no SSH route in.
- `student` has no passwordless sudo. Root-owned files (system cron, `/etc/systemd/system`, the root backup folder) can't be read.

### Which database is production

**Production is container `arbor-email-db`, database `arbor_email_dev`.** The `_dev` suffix is historical. The containers named `arbor-prod-db`, `arbor-staging-db` and `arbor-dev-db` belong to the September team stack in `/srv/team-arbor` and **do not** back the live site.

| Database | Container | Owner role | App role | Used by |
|---|---|---|---|---|
| `arbor_email_dev` | `arbor-email-db` | `arbor_email` | `arbor_public_app` | Live site |
| `arbor_mvc_dev` | `arbor-mvc-db-1` | `arbor_mvc` | `arbor_demo_app` | Private demo app |

Both run PostgreSQL 16.14 with TLS on, on internal Docker networks (`arbor-public-dbnet`, `arbor-demo-dbnet`).

`arbor_email_dev` also has a read-only `prod_read` schema: 50 views owned by `arbor_team_prod_view_owner`, read by `arbor_team_prod_readonly`. Changing the type of a column one of those views uses fails unless the view is dropped and recreated identically in the same transaction. Container `arbor-prod-team-tunnel` relays 127.0.0.1:15433 to this database for that read-only access.

### Server paths

| Path | Contents |
|---|---|
| `/srv/arbor-full/compose.json` | Compose project `arbor-full`: both databases, the demo app, the edge proxy, and the old single-container public app (stopped) |
| `/srv/arbor-full/*.env` | Env files for each app and database (owner-only) |
| `/srv/arbor-full/public.jwt.key`, `demo.jwt.key` | JWT signing keys, mounted at `/run/arbor/jwt.key` |
| `/srv/arbor-full/*.private.json` | Deployer admin login, database and webhook secrets |
| `/srv/arbor-full/certs/` | Local CA and database TLS certificates |
| `/srv/arbor-full/rles-edge.mjs` | Edge proxy code |
| `/srv/arbor-full/routing/active.json` | **Which slot is live:** `{release, publicPort, previousPublicPort}` |
| `/srv/arbor-full/deployment.lock` | Shared lock for deploys, backups and migrations |
| `/srv/arbor-full/auto-deploy/` | Deployer: `auto_release.py`, `blue_green_release.py`, `daily_backup.py`, marker files, `status.json`, `activation.json`, `service.log` |
| `/srv/arbor-full/auto-deploy/releases/<sha>/` | One folder per release: source checkout, image record, slot compose file, pre-release database dumps |
| `/srv/arbor-full/auto-deploy/daily-backups/<UTC>/` | Daily dumps |
| `/srv/arbor-full/auto-deploy/migrate_reviewed_*.py` | Guarded migration scripts, one per migration batch |
| `/srv/arbor-full/releases/` | Old manual rollouts (October to November 5); no longer used |
| `/srv/arbor-backups/` | Pre-migration dumps (`release-*`, `pr*-*`) and root's daily full backups (`full/`) |
| `/srv/team-arbor/` | September team dev/staging stack and its own docs; not the live site |

### How requests reach the app

```mermaid
flowchart LR
    RIT[RIT front proxy] --> Edge[arbor-rles-edge<br/>172.16.0.2:8080]
    Edge -->|reads routing/active.json| Green[arbor-email-app-green<br/>127.0.0.1:18082]
    Edge -.standby.-> Blue[arbor-email-app-blue<br/>127.0.0.1:28082]
    Green --> DB[(arbor-email-db)]
    Blue --> DB
```

- The edge (`rles-edge.mjs`) reads `routing/active.json` on every request, forwards to that port and adds an `x-arbor-release` header with the live commit.
- Missing `/assets/*` files fall back to the previous slot so open browser tabs keep working during a switch. API calls never fall back.
- **Check the live version:** `curl -sD - https://collaboratory.webdev.gccis.rit.edu/api/health` shows `x-arbor-release` and `{"status":"ok","database":"connected"}`.
- Host nginx on 172.16.0.2:443 and 127.0.0.1:8443 still points at the stopped legacy container and returns 502. Ignore it.

### Services

| Unit (user `student`, lingering on) | What |
|---|---|
| `arbor-auto-release.timer` → `.service` | Runs the deployer about every 60 seconds |
| `arbor-daily-backup.timer` → `.service` | Daily database backup at 03:30 (catches up after downtime) |
| `arbor-rles-setup-tunnel.service` | The SSH reverse tunnel |
| `arbor-retire-<sha>-<port>` | Temporary unit that stops the old slot 30 seconds after a release |

The repo copies are in `deploy/` (`arbor-auto-release.*`, `arbor-daily-backup.*`). A root cron job (`/etc/cron.d/arbor-full-backup`) also runs a daily full backup at 03:20.

### Release pipeline

**Merging to `main` is the deploy.** Nothing on GitHub pushes to the server. Every minute the deployer:

1. Reads the latest `main` commit with `git ls-remote`.
2. **CI gate:** requires these GitHub Actions checks to have passed on that exact commit: `verify`, `sponsor-rehearsal`, `launcher-docker`, `launcher-unit (ubuntu-latest)`, `launcher-unit (macos-latest)`, `launcher-unit (windows-latest)`. The latest `main` push runs of `mvc-verify.yml`, `dev-setup.yml` and `sponsor-hosting.yml` must also have passed. While waiting it checks GitHub at most every 4 minutes.
3. **Builds the image** from a clean checkout of that commit (started early, while CI runs, when `prebuild.enabled` exists; held if free disk is under 2 GiB).
4. **Schema gate:** reads `app_migration` in both databases. A migration in the repo that isn't applied stops the release with `Reviewed migration is required before rollout: <file>`; a checksum difference also stops it.
5. **Backs up** both databases into the release folder and checks each dump is readable.
6. **Starts the standby slot** (18082 green or 28082 blue) and smoke-tests it: health, admin sign-in, session, admin users, training catalog, classes, every asset the home page references, and a 401 for an anonymous admin request.
7. Updates the private demo app.
8. **Rechecks** that nothing changed, `PAUSED` is absent, `main` is still this commit and CI is still green.
9. **Switches:** atomically rewrites `routing/active.json`, then repeats the smoke tests through the public URL and requires `x-arbor-release` to match.
10. **Retires** the old slot 30 seconds later (stopped, not deleted).

A release takes seconds once CI is green (the November 23 release: 8.7 s to prepare, 0.67 s to switch and verify).

`status.json` shows the phase: `waiting-for-ci`, `deploying`, `deployed`, `blocked` or `paused`. A failed commit stays `blocked` until a newer commit reaches `main` or an operator runs `auto_release.py --retry`. Details: [AUTO-DEPLOYMENT.md](AUTO-DEPLOYMENT.md), [prewarmed-production-releases.md](prewarmed-production-releases.md).

`.github/workflows/release.yml` (manual, builds to GHCR and runs `deploy/deploy-arbor.sh` over SSH) is an alternative path. It is **not** what deploys the live site.

### Pausing

```sh
touch /srv/arbor-full/auto-deploy/PAUSED      # stop releases (also skips the daily backup)
mv /srv/arbor-full/auto-deploy/PAUSED /srv/arbor-full/auto-deploy/PAUSED.<reason>   # resume
```

Rename rather than delete, so there is a record of why it was paused.

### Production migrations

The deployer never migrates. When a merge adds a migration, the release blocks until an operator applies it:

1. Copy the newest `auto-deploy/migrate_reviewed_*.py` and update it for the new files.
2. Run `prepare`: takes the deployment lock, dumps both databases to `/srv/arbor-backups/release-<date>-<sha7>/`, restores them into a scratch database and rehearses the migration, online phase, grants and verification on the copy.
3. Copy the dumps off the server and verify their checksums.
4. Run `apply` within one hour of `prepare`: applies the pending files in one transaction, records checksums, runs the online phase and grants, then `verify-migrations`.
5. Run `auto_release.py --retry`.

Remember the `prod_read` views (above): column type changes must recreate them in the same transaction, and restored scratch copies lack those roles.

### Backups

| Backup | What | When | Kept | Where |
|---|---|---|---|---|
| Daily (`daily_backup.py --keep 14`) | `pg_dump -Fc` of `arbor_email_dev` and `arbor_mvc_dev`, checked with `pg_restore --list` | 03:30 daily | Newest 14 | `/srv/arbor-full/auto-deploy/daily-backups/<UTC>/` |
| Pre-release | Same two databases | Every release | Not pruned | `/srv/arbor-full/auto-deploy/releases/<sha>/` |
| Pre-migration | Same two databases | Every migration | Not pruned | `/srv/arbor-backups/release-*` |
| Root full backup | Every database container plus `/srv/arbor-full` **including secrets** | 03:20 daily | Not pruned | `/srv/arbor-backups/full/<UTC>/` (root only) |

- The daily backup skips (and logs) when `PAUSED` exists, free disk is under 2 GiB, or a deploy holds the lock for more than 40 minutes. Status: `auto-deploy/daily-backup.json`.
- **Every backup is on the same VM.** Nothing copies them off the server automatically. Losing the VM loses the backups.
- `pg_restore --list` only proves a dump is readable. The only full restore test is the one `prepare` does before a migration.

### Restore

There is no production restore script. To restore the live database from a dump:

1. Pause releases (`PAUSED`) and stop both public slots.
2. Create a new empty database in `arbor-email-db` and `pg_restore --no-owner --no-privileges --exit-on-error` the chosen `arbor_email_dev.dump` into it.
3. Re-apply the grants for `arbor_public_app` and the `prod_read` roles; `--no-owner` dumps don't carry them.
4. Point `PGDATABASE` in `arbor-email-app.env` at the new database, start the slot and check `/api/health`.

This procedure has not been rehearsed end to end on the RLES server. Restoring a dump loses every change made after it was taken.

### Rollback

- **Automatic:** any failure before the switch stops the standby and leaves the live slot alone. A failure after the switch puts `routing/active.json` back. An interrupted switch is rolled back on the next run.
- **Manual, app only:** pause releases; start the previous slot with `docker compose -p arbor-public-<color> -f auto-deploy/releases/<old-sha>/public-slot.json up -d --wait`; check it on its local port; write its port back into `routing/active.json`. The previous slot is kept (stopped) after each release.
- **Migrations are forward-only.** There are no down migrations. Leave applied migrations in place when rolling back the app; the old code runs on the newer schema. Restoring a pre-migration dump is the last resort and loses data.
- Before rolling back past migration `057`, turn studio readers off. See [AUTO-DEPLOYMENT.md](AUTO-DEPLOYMENT.md) and [prewarmed-production-releases.md](prewarmed-production-releases.md) for this and for replaying Stripe webhooks after a rollback.

### Known issues on the server (November 23, 2026)

- Deployer code doesn't update itself. Changes under `deploy/` must be installed by hand. The installed `rles-edge.mjs`, `~/arbor-site` and `local-frontend-tools/blue_green_release.py` differ from the repo.
- `compose.json` no longer matches the running containers. **Never `docker compose up` the whole `arbor-full` project**; it would recreate the databases' containers and start the old public app.
- The edge doesn't yet pass the client's real address, so sign-in rate limits are shared by everyone behind the RIT proxy.
- Disk is 69% full (64 of 98 GB). Release dumps, root backups, about 40 stopped rehearsal containers and 13 leftover `arbor_*_mvc_test` scratch databases are never cleaned up.
- An unexplained MongoDB server runs on 127.0.0.1:27017.

## 14. Sponsor hosting (AWS)

The studio's hosting is AWS, following the team's original plan. Steps are in [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md); the stack is [`deploy/aws/arbor.yaml`](../deploy/aws/arbor.yaml). `npm run aws` ([`deploy/aws/arbor-aws.mjs`](../deploy/aws/arbor-aws.mjs)) runs setup, releases and server commands from any computer, and is how an AI agent does the setup; [`deploy/aws/agent-access.yaml`](../deploy/aws/agent-access.yaml) gives it limited permissions.

| | AWS (sponsor) | RLES (team, during the project) |
|---|---|---|
| Website | S3 behind CloudFront | Served by the app |
| API | EC2 (Docker) behind an internal Application Load Balancer, reached through a CloudFront VPC origin | Two app slots behind a custom edge proxy |
| Database | RDS PostgreSQL 16, private subnets, encrypted, verified TLS from the app | PostgreSQL containers on the same VM |
| HTTPS | CloudFront with an ACM certificate | RIT front proxy |
| Secrets | Secrets Manager, rendered into tmpfs on each start | `/srv/arbor-full/*.env`, `*.jwt.key`, `*.private.json` |
| Email | Brevo or SendGrid (the stack's `EmailProvider`) | Brevo |
| Build | CodeBuild from the source package, image in ECR | Built on the VM from `main` |
| Deploy | `npm run aws -- deploy <package>`: build, migrations, then a stack update with the new `ImageTag`; the new server must pass setup and health checks before it replaces the old one | Automatic after CI, blue/green |
| Migrations | `sudo arbor migrate TAG` (snapshot first); a release with unapplied migrations refuses to start | Guarded scripts with a rehearsal |
| Backups | RDS automatic backups with point-in-time recovery (14 days), snapshots before migrations | Daily dumps on the same VM |
| Restore | `RestoreFromSnapshot` stack parameter | No script |
| Admin access | Systems Manager Session Manager, no SSH | SSH through serveo.net |

`docs/hosting/` (Docker Compose + Caddy on one Ubuntu server, [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md)) remains as a cheaper single-server alternative.

### How the AWS setup was tested

| Part | How it was checked |
|---|---|
| CloudFormation template | `cfn-lint` (AWS resource specifications) passes |
| Build steps | The CodeBuild commands were run locally: image built from AWS's public image mirror, website extracted, cache rules applied |
| Server tool | Run for real against stand-ins (TLS-only PostgreSQL requiring certificate verification like RDS, a local registry for ECR, a stub `aws` command): new database setup with all migrations, app start and health check, rolling-update boot on an existing database, `migrate` with snapshot, `promote-owner`, and restore from both kinds of dump. This found and fixed two restore problems before handoff |
| App behind CloudFront | Requests carrying the site's address are accepted, others refused; API responses are never cached; page routing matches the app's own |
| SendGrid | 168 unit and 742 integration tests pass, including signed webhooks with real ECDSA keys |
| `npm run aws` | 23 tests against a stand-in AWS command that models the stack, builds, secrets and the app server: first setup in the right order, the template taken from the package, reruns that change nothing, migrations with a snapshot before a release, rollbacks, every stop for a person, secrets never printed or passed on a command line, and server commands limited and quoted |
| Agent access | `cfn-lint` passes for `agent-access.yaml`; the policy was checked by hand against every AWS call the tool makes |
| Real AWS account | November 28, 2026, in US East (Ohio), by an agent with the limited access: first setup, an update to a newer package, a backup restore, a rollback, signed reader and gateway messages from the Orange Pi recorded in the site's tap history, the agent's limits (deletes, other secrets and a free shell all refused), and removing everything. It found and fixed: a build file CodeBuild refused, a load balancer rule that blocked CloudFront (every API call timed out), the tool ignoring the profile's region, older tools unable to deploy newer packages, a restore that left the old database running, and missing teardown steps |
| **Not yet done** | **Live email delivery (Brevo or SendGrid), Stripe, a custom domain and alarm emails on AWS.** Do one end-to-end run with email ([AWS-DEPLOYMENT.md §16](AWS-DEPLOYMENT.md#16-before-launch)), then delete the stack before the studio's real launch |

## 15. Troubleshooting

### Startup

| Message | Fix |
|---|---|
| `relation "app_session" does not exist` | Database not migrated. Run the migrations |
| `The database does not recognize APP_TIME_ZONE <zone>` / `APP_TIME_ZONE must be an IANA time zone name` | Use a zone like `America/New_York` |
| `ARBOR_DB_POOL_MAX must be an integer from 1 to 30` | Fix the value |
| `JWT_SECRET_FILE is required in production.` / `...at least 32 random bytes.` | Point `JWT_SECRET_FILE` at a readable key file. Don't generate a new key for an existing site; it signs everyone out |
| `Studio checkout only accepts a Stripe test key` | Only `sk_test_`/`rk_test_` keys work |
| `Stripe studio webhook secret and APP_ORIGIN required` | Set both whenever a Stripe key is set |
| `BREVO_API_KEY is required when EMAIL_ENABLED=true` | Add the key or turn email off |
| `SENDGRID_API_KEY is required when EMAIL_ENABLED=true and EMAIL_PROVIDER=sendgrid` | Add the key, or turn email off |
| `EMAIL_PROVIDER must be brevo or sendgrid` | Fix the value, or remove it for Brevo |
| `SENDGRID_WEBHOOK_PUBLIC_KEY must be the ECDSA P-256 verification key ...` | Copy the verification key from SendGrid's signed Event Webhook settings, not the API key |
| `Real email sending cannot be enabled with demo login` | Turn one of them off |
| `Production email links require HTTPS APP_ORIGIN` | Use an `https://` origin |
| `ACCESS_CARD_HASH_KEY must contain at least 32 characters` | Fix the key. Don't change it on a live site; it breaks every card and reader |

### Database

| Symptom | Cause / fix |
|---|---|
| Log: `Database connection lost` | The database restarted or the network dropped. The pool reconnects; requests in progress fail |
| `ECONNREFUSED` on a local database port | The database container isn't running. Start it; data isn't lost |
| `Migration checksum mismatch: <name>` | An applied migration file was edited. Restore it from git; put changes in a new migration |
| Migration fails with a lock timeout | The live site held a lock longer than 250 ms. Retry at a quieter time |
| Release blocked: `Reviewed migration is required before rollout` | A migration needs applying (section 13) |
| `Demo setup is limited to a dedicated database ending _mvc_dev or _mvc_test` | Demo seeding refuses other databases on purpose |
| `Use explicit PGHOST/PGPORT/PGUSER/PGDATABASE for an isolated PostgreSQL test server.` | Set the `PG*` variables and unset `DATABASE_URL` before integration tests |

### Payments and email

| Symptom | Cause / fix |
|---|---|
| 400 `INVALID_SIGNATURE` on the Stripe webhook | Wrong `whsec_` (from another endpoint or an old `stripe listen` session), or a proxy changed the body |
| 503 `PAYMENTS_UNAVAILABLE` | Stripe isn't configured |
| 503 `PAYMENTS_BUSY` | Too many requests waiting on Stripe; try again |
| 409 `RECONCILE_REQUIRED` / `REFUND_RECONCILE` | A refund needs staff to match it by hand in Stripe |
| Startup log `Email delivery: OFF` | `EMAIL_ENABLED` isn't `true`; sign-ups can't be confirmed |
| Log says Brevo refused the account | Check the Brevo key, authorised IPs and credits. Emails stay queued until fixed |
| Email sent but not received | Check `app_notification_delivery_status` and the Brevo logs; use Resend rather than signing up again |
| Brevo webhook 503 `WEBHOOK_DISABLED` / 401 | `BREVO_WEBHOOK_TOKEN` unset / wrong |
| Log says SendGrid refused the account | Check the SendGrid API key, its Mail Send permission and the verified sender. Emails stay queued until fixed |
| SendGrid webhook 503 `WEBHOOK_DISABLED` / 401 | `SENDGRID_WEBHOOK_PUBLIC_KEY` unset / wrong key, or the request is more than 10 minutes old |

### Production server

| Symptom | Check |
|---|---|
| New merge isn't live | `auto-deploy/status.json`: `waiting-for-ci` (CI still running or failed), `blocked` (see `service.log`, then `--retry`), `paused` (`PAUSED` file exists) |
| `Another deployment owns the lock` | A backup or migration is running; it clears itself |
| Site returns 502 | `routing/active.json` port vs `docker ps`; `curl http://127.0.0.1:<port>/api/health` on the server |
| Can't SSH in | The serveo tunnel is down; someone with console access must restart `arbor-rles-setup-tunnel.service` |

### Never do this to fix a problem

- `docker compose down -v`, reseeding, or running the `ddl/` scripts against a shared or production database.
- `docker compose up` on the whole `arbor-full` project.
- Editing an applied migration.
- Regenerating `JWT_SECRET_FILE` or `ACCESS_CARD_HASH_KEY` on a live site.
- Restoring a database backup to undo an app release.
