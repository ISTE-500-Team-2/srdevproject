# ARBOR Backend and Server Guide

**For:** developers and operators taking over the ARBOR backend  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Describes:** the code in this package (`VERSION.txt` gives the commit) and its production hosting on AWS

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
13. [The team's RIT server (RLES, until December 12, 2026)](#13-the-teams-rit-server-rles)
14. [Production hosting (AWS)](#14-production-hosting-aws)
15. [Troubleshooting](#15-troubleshooting)

## 1. Architecture

```mermaid
flowchart TB
    Browser -->|HTTPS| CF[CloudFront]
    CF -->|website files| S3[(S3)]
    CF -->|/api/*| ALB[Internal load balancer]
    ALB --> App[ARBOR app<br/>Node + Express]
    App --> DB[(RDS PostgreSQL 16)]
    App -->|test mode only; off on the studio's site| Stripe
    App -->|email API| Email[Brevo or SendGrid]
    Stripe -->|webhook| CF
    Email -->|webhook| CF
    Pi[Orange Pi<br/>wifi_controller.py] -->|HTTP over Wi-Fi,<br/>HMAC link key| Reader[Reader<br/>big ESP32 or Obsidian]
    Pi -->|HTTPS, reader ID + secret<br/>/api/devices/decision| CF
```

The diagram is the studio's production setup on AWS (section 14).

| Piece | Details |
|---|---|
| Runtime | Node `>=24.22.1 <25`, TypeScript 6, ES modules (`backend/package.json`) |
| Web framework | Express 5 |
| Database driver | `pg` 8, one connection pool per process (`src/db.ts`) |
| Sign-in tokens | `jose` (HS256 JWT) and `bcryptjs` (cost 12) |
| Payments | `stripe` SDK, test mode unless `STRIPE_MODE=live` |
| Email | Brevo or SendGrid HTTP API, chosen by `EMAIL_PROVIDER` (`src/notifications/transport.ts`) |
| Frontend | React 19 + Vite 8, built to `frontend/dist` and served by the same Express process |
| Container | `Dockerfile`, image `node:24.22.1-bookworm-slim`, runs as user `node` on `0.0.0.0:8080` |

On AWS the website is served from S3 through CloudFront and the app serves only `/api`. On the single-server setup (`docs/hosting/`) and the team's RIT server, one process serves the API (`/api/...`) and the built website. In development, Vite runs on port 5173 and forwards `/api` to the backend on 8080.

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
8. Built website files. Files with a content hash in their name are cached for a year; everything else is `no-cache`. Any other page path returns `index.html`, except paths with a segment starting with a dot (`/.env`) or a file extension in the last segment (`/missing.js`), which return 404.

### Background jobs

Each job runs inside the app process on a timer, one run at a time.

| Job | Every | File |
|---|---|---|
| Email outbox, expiry reminders, pending sign-up cleanup, reader health check | `EMAIL_WORKER_INTERVAL_MS` (default 60 s) | `src/notifications/runtime.ts` |
| Retire superseded policies | 15 s | `src/policyLifecycle.ts` |
| Equipment checkout reconciliation, day-pass refund retries | 15 s | `src/equipmentReconciliation.ts` |
| Studio hold reconciliation (does nothing without Stripe) | 60 s | `src/studios/holdReconciliation.ts` |
| Reader lease and event cleanup | 60 s | `src/readerLeaseCompaction.ts` |

More than one app container can point at the same database, for example during a release, when the new copy starts beside the old one before traffic moves to it (a blue/green switch on the RIT server, a rolling replacement on AWS). The email outbox and refund checks claim rows with `FOR UPDATE SKIP LOCKED`, and reader cleanup takes an advisory lock, so two copies don't do the same work.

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
| `backend/src/billing/` | Stripe memberships, day passes, equipment checkout, refunds, pricing; staff selling a plan or pass for a member (`staff.ts`) |
| `backend/src/studios/` | Studio rentals, the Stripe client and the Stripe webhook |
| `backend/src/notifications/` | Brevo and SendGrid email, outbox worker, templates, webhooks |
| `backend/src/confirmation/` | Sign-up confirmation, password reset, email change |
| `backend/src/reports/`, `reports.ts` | Staff reports and CSV/PDF export |
| `backend/src/scripts/` | `migrate`, `online-migrations`, `verify-migrations`, `seed-demo`, `init-demo`, `configure-mvp-catalog`, `backup-environment`, `environment-inventory` |
| `backend/src/*.ts` (other) | Feature modules that each export their own router: `deviceAccess`, `readerSetup`, `readerHealth`, `readerManagement`, `accessCards`, `trainingClasses`, `classManagement`, `certifications`, `minorSupervision`, `serviceNotices`, `accountMode`, `equipmentManagement` (`readerRegistry` and `policyLifecycle` are helpers with no router) |
| `backend/test/` | Unit and integration tests |
| `database/migrations/` | Versioned SQL migrations (79 files) |
| `ddl/` | Original schema and sample-data scripts (see [PostgreSQL](#10-postgresql)) |
| `deploy/aws/` | The AWS setup: CloudFormation stack, `npm run aws` tool, server tool `host/arbor` |
| `deploy/reader/` | Orange Pi tools from development: `move_gateway.py` (repoints an existing gateway's controllers at another site) and the USB setup gateway for the mini reader. The studio's gateway setup ([HARDWARE-GUIDE.md §6](HARDWARE-GUIDE.md#6-orange-pi-gateway)) uses neither |
| `deploy/` (other) | Release tooling for the team's RIT server (Python, section 13) |
| `firmware/arbor_reader/` | Reader firmware for the big reader and Obsidian, its host tests (`tools/`), and the Orange Pi controller (`controller/wifi_controller.py`, `reader_admin.py`) |
| `hardware/` | Reader and Pi case files (`case/`), the Obsidian board order package (`obsidian/`), and an Orange Pi image and dashboard imported from the team's gateway repository (`orange-pi-image/`) |
| `docs/hosting/` | Sponsor self-hosting template |

The older controllers → services → models layering ([MVC.md](MVC.md)) still holds for the original features. Newer features live in single modules that define their own router and run SQL directly (for example `trainingClasses.ts`, `billing/routes.ts`).

## 3. API organization

Everything is under `/api`. Reader, setup-gateway and webhook routes are mounted in `src/app.ts`, before JSON parsing. Mounting order in `src/routes.ts`:

1. Public routes (health, config, sign-in, images).
2. The sign-in requirement, for everything after it.
3. Feature routers: classes, minor supervision, certifications, studios, member billing.
4. Member routes.
5. `requireStaff` on all of `/admin`.
6. Staff routers: equipment management, account mode, staff purchases (`billing/staff.ts`), reports, service notices, readers and cards, reader setup.
7. The `/admin` routes defined in `routes.ts` itself.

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
| `GET`, `POST /admin/users/:id/purchase` | `billing/staff.ts` | Offers for a member; staff start a plan or pass checkout for them | Staff + `entitlement:create`; staff accounts: admin |
| `POST /admin/users/:id/memberships/:membershipId/stop-renewal` | `billing/staff.ts` | Stop a member's card renewal, also while their account is restricted | Staff + `entitlement:update`; staff accounts: admin |
| `/admin/equipment*` | `equipmentManagement.ts` | Equipment management | Staff can read; adding, editing, hiding from members, removing and outages need the `equipment` create, update and delete permissions (Administrator) |
| `/admin/account-mode`, `/admin/account-mode/end` | `accountMode.ts` | Staff acting inside a member's account | Staff |
| `/admin/reports`, `/admin/reports/export` | `reports.ts` | Reports | Staff (`audit:read`) |
| `/admin/service-notices*` | `serviceNotices.ts` | Read: staff. Send/resolve: admin | Staff / admin |
| `/admin/access/*`, `/admin/users/:id/access-readiness` | `readerManagement.ts`, `accessCards.ts`, `readerHealth.ts`, `readerSetup.ts`, `deviceAccess.ts` | Readers, cards, overrides, reader health, reader setup | Staff; adding/enabling/setting up readers needs `reader:update` (admin) |
| `POST /devices/decision` | `deviceAccess.ts` | Card tap or heartbeat from a reader | Reader (HMAC) |
| `POST /devices/setup/poll` | `readerSetup.ts` | Setup gateway poll; used only by the optional USB setup service | Orange Pi (HMAC) |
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
  | Out of range, bad date or time, bad text representation, NUL character (22003, 22007, 22008, 22P02, 22021, 22P05) | 400 `INVALID_INPUT` |
  | Bad or oversized JSON | 400 / 413 |
  | Anything else, including other 22xxx codes | 500 `INTERNAL_ERROR`, logged without request bodies |

- **Validation:** hand-written field helpers in `src/domain.ts` (`textField`, `emailField`, `passwordField`, `positiveId`, `reservationWindow`, ...) using the `validator` package. No schema library.
- **Origin check:** applies to every request except GET, HEAD and OPTIONS. A request with an `Origin` that isn't allowed, or with `Sec-Fetch-Site: cross-site`, gets 403 `ORIGIN_FORBIDDEN`; a request with no `Origin` passes. The body must be `application/json` (else 415) and a JSON object. Allowed origins are `APP_ORIGIN`, or localhost on `PORT` and 5173 in development.
- **CORS:** none. The site is same-origin only.
- **CSRF:** every state-changing route checks the `X-CSRF-Token` header against the session's token (`requireCsrf`).
- **Rate limits:** in-process memory, per IP address (an IPv6 /56 counts as one). Limits reset when the process restarts and are not shared between containers.

  | Route | Limit | Window |
  |---|---|---|
  | Sign-in | 10 failures per account per address, 30 per address, 100 per account across all addresses | 15 minutes |
  | Sign-up | 30 per address | 15 minutes |
  | Token refresh | 120 failures per address | 1 minute |
  | Profile changes | 60 per account | 15 minutes |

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
- A **refresh family** is one sign-in: the chain of refresh tokens that rotation issues from it, and the access tokens issued alongside them. A token is only accepted if its session row exists and its refresh family is not revoked (`src/models/SessionModel.ts`). The user is reloaded from the database on every request; suspended accounts are refused immediately.
- **Refresh:** `POST /api/auth/refresh` with the cookie and `X-CSRF-Token` rotates both tokens. Reusing an old refresh token within 15 seconds is allowed (parallel tabs). Reuse after that revokes the whole family. The frontend coordinates refreshes across tabs with a browser lock (`frontend/src/lib/api.ts`).
- **Sign-out** revokes the family and clears the cookie.
- **Password change or reset** revokes every sign-in for that account.
- **Signing everyone out** means revoking every refresh family: `UPDATE app_refresh_family SET revoked = true WHERE NOT revoked;` (on AWS through `sudo arbor psql -c`). That also ends current access tokens, because each request checks its family. Replacing the JWT signing key doesn't sign anyone out: refresh tokens are random values, not JWTs, so it only invalidates current access tokens, and browsers get new ones with their refresh cookie.

### Recovery

- **Password reset:** single-use token, 30 minutes, stored as a hash; at most one request per minute per account. Admins can send a reset for someone else.
- **Email change and confirmation:** 24-hour tokens.
- **Passwords:** bcrypt cost 12; passwords over 72 bytes are refused rather than cut short (`src/passwords.ts`).
- **No account lockout table.** Only the in-memory rate limits above. Someone with many IP addresses can keep one account locked out of sign-in for 15 minutes at a time (noted in `src/routes.ts`).
## 5. Permissions

### Roles

| Role | Notes |
|---|---|
| `admin` | Passes every permission check |
| `staff` | Staff workspace, with the permissions granted to the role |
| `instructor` | Training and certification work; can never create reservations |
| `member`, `student` | Member pages |
| `subscriber`, `day_pass` | Display labels, worked out from the member's current memberships and passes whenever an account is shown; never stored (migration `062_purchase_roles.sql`, `src/models/staff/people.ts`). They grant nothing |

### How checks work

- **Server side is the only real check.** `requireUser` (`src/middleware/auth.ts`) loads the person's current roles from the database on every request. Role claims in the JWT are never used for decisions.
- `requireStaff` needs `staff` or `admin`. It guards all of `/admin` and some routes in the classes, billing and minor-supervision modules.
- `requirePermission(resource, action, scope)` (`src/middleware/permissions.ts`) looks up `role` → `role_permission` → `permission` for the person's roles. An explicit deny beats any grant. `own` scope also checks the record belongs to the person.
- Non-admins can never change `role`, `permission`, `role_permission` or `user_role`. That makes role assignment admin-only in practice (`src/auth.ts`). The tier pricing endpoint (`/billing-management/pricing`) also needs `role:update`.
- Some admin checks are inside services: sending service notices, admin password resets, waiver copies, reader configuration.
- `reader:update` is admin-only (migration `059_reader_configuration_permission.sql`). Staff can still turn a reader off.
- **Account mode:** staff can open a member's account to help them. Writes are limited to an allowlist and every open/close is audited (`src/accountMode.ts`).
- **Frontend:** `RequireUser` and `RequireStaff` in `frontend/src/components/RouteGuards.tsx` only decide what the UI shows. The server enforces everything.

`requireAdmin` and `requireOwnershipOrAdmin` in `src/auth.ts` are unused.

## 6. Readers and the Orange Pi gateway

Hardware, wiring and gateway setup are in the [Hardware Guide](HARDWARE-GUIDE.md). This section covers what the backend expects.

The studio has two kinds of reader, both running the firmware in `firmware/arbor_reader/`: the **big reader**, an ESP32 board with a PN532 NFC module, and **Obsidian**, the team's own circuit board with a PN7160 NFC chip. The smaller ESP32-C3 "mini" reader and its USB setup gateway were for development only.

### Studio readers

The Orange Pi runs one `wifi_controller.py` per reader, each as a systemd user service named `arbor-*`. Lingering is on for the Pi's user, so these services start at boot without anyone signing in. Setup and config: [HARDWARE-GUIDE.md §6](HARDWARE-GUIDE.md#6-orange-pi-gateway).

- **Pi to reader:** HTTP over Wi-Fi to the reader's address. Every request and reply is signed with HMAC-SHA256 using the 32-byte link key the two share, and the card UID arrives sealed so only the key holder can read it. The Pi reads the reader's state every 0.2 seconds and sends it a signed `controller_status` every second.
- **Heartbeat:** every 10 seconds the Pi posts `{"action":"heartbeat","eventId":"<uuid>"}` to `/api/devices/decision` over HTTPS, signed with the reader ID and secret (below). It accepts only `allowed: false`, `reason: "HEARTBEAT"`, `leaseSeconds: 0` and a `mode` of `access`, `enroll` or `disabled`. `disabled` (the reader is switched off in the website) stops it asking for decisions.
- **A tap:** the Pi posts `{"uid","eventId","checkIn":true}` and needs the answer within 1.8 seconds. An approval carries `expiresAt` and a lease: the website caps it at 5 seconds, and the Pi refuses a lease of 0 or more than 5 seconds.
- **The decision:** the Pi sends the reader a signed `access_decision` command with the reader's session, the next counter value, the `scan_id` of the waiting tap and `approved` or `denied`. An approval also carries `grant_ms`, at most 2,000 ms and ending 50 ms before the lease runs out; the reader refuses a grant that is too long or already over.

### Card taps and heartbeats: `POST /api/devices/decision`

| Header | Value |
|---|---|
| `X-Reader-ID` | Reader ID, `[a-zA-Z0-9_-]{1,64}` |
| `X-Reader-Timestamp` | Milliseconds since 1970, within 15 seconds of server time |
| `X-Reader-Signature` | Hex `HMAC-SHA256(readerSecret, timestamp + "\n" + rawBody)` |

- Body limit 2 kB. Every request carries an `eventId` UUID; a repeated tap `eventId` is refused with 409 `REPLAYED_EVENT`.
- Reader secrets are stored encrypted (AES-256-GCM, key derived from `ACCESS_CARD_HASH_KEY`). Card UIDs are stored only as an HMAC plus the last four characters (`src/readerRegistry.ts`).
- A decision must finish within 1.8 seconds; otherwise the answer is `allowed: false`, `VERIFICATION_TIMEOUT`.
- A heartbeat (`{ "action": "heartbeat", "eventId": ... }`) marks the reader seen. A reader shows online if heard from within 45 seconds.
- Only the development USB gateway (`deploy/reader/`) adds a `health` field, its view of the reader; when that says the reader is unreachable, the reader isn't marked seen. `wifi_controller.py` sends no `health`.
- The reply is plain JSON and is not signed by the server. The Orange Pi signs its own message to the reader.

### Reader setup: `POST /api/devices/setup/poll`

Used only by the USB setup service for the development mini reader (`arbor-reader-setup`, `deploy/reader/setup_agent.py`). The studio's setup doesn't use it: studio readers are added by hand ([HARDWARE-GUIDE.md §7](HARDWARE-GUIDE.md#7-adding-a-reader)).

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
| `TRUST_PROXY` | | not trusted | Hop count (1–10) or a list of addresses/subnets. Set it behind a proxy so rate limits see real client addresses. AWS sets `2` (CloudFront, then the load balancer) |
| `ENABLE_DEMO_LOGIN` | | off | One-click demo accounts. Only `true` turns it on. Not allowed in production or with email on |
| `STUDIO_CONTACT_EMAIL`, `STUDIO_CONTACT_PHONE` | | built-in default email / none | Contact details shown to members |

### Secrets and keys

| Variable | Required | Purpose |
|---|---|---|
| `JWT_SECRET_FILE` | Production | Path to the signing key file, at least 32 bytes. Replacing it invalidates current access tokens only; browsers renew them with their refresh cookie (section 4) |
| `JWT_DEV_KEY_FILE` | | Development key path, created automatically. Default `.local/jwt-signing.key` in the working directory; `npm run dev` sets `.local/demo-jwt.key`, `dev:email` `.local/email-jwt.key` |
| `JWT_ACCESS_SECONDS`, `JWT_REFRESH_SECONDS` | | Token lifetimes (section 4) |

Only the JWT key has a `_FILE` form. The database URL, Stripe keys and email keys are plain environment values, so keep the env file readable only by its owner.

### Database

| Variable | Default | Purpose |
|---|---|---|
| `DATABASE_URL` | | Connection string. If unset, the standard `PGHOST`, `PGPORT`, `PGUSER`, `PGPASSWORD`, `PGDATABASE` are used |
| `PGSSLMODE` | | `verify-full` on AWS: TLS with certificate and host name checks. The app trusts the RDS certificate authority through `NODE_EXTRA_CA_CERTS` |
| `PGSSLROOTCERT` | | The RDS certificate bundle for `psql`, `pg_dump` and `pg_restore` run by `deploy/aws/host/arbor`. The app itself doesn't read it |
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
| `ACCESS_SETUP_GATEWAYS_JSON` | `[{id, name, secret}]` for each Orange Pi setup gateway (up to 20). Used only by the USB setup service for the development mini reader (`arbor-reader-setup`); the studio's setup leaves it empty |

Reader access is off when both `ACCESS_CARD_HASH_KEY` and `ACCESS_READERS_JSON` are unset.

### Example and compose files

| File | Use |
|---|---|
| `.env.example` | Copy to `.env.local` for local email and Stripe test settings |
| `docs/hosting/sponsor.env.example` | Copy to `.env.sponsor` for a sponsor installation |
| `compose.dev.yml` | Local PostgreSQL only; started by `npm run dev` |
| `compose.mvc.yml` | Self-contained Docker demo: database on 127.0.0.1:25432, app on 127.0.0.1:8081, demo login on |
| `compose.preview.yml` | Adds a hot-reloading Vite container on top of `compose.mvc.yml` |
| `deploy/compose.release.yml` | App container for the team's RIT server only (section 13) |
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
| AWS tool | `node --test deploy/aws/arbor-aws.test.mjs` | Nothing |
| RIT server release tooling | `python3 deploy/test_<name>.py`; `node --test deploy/rles-edge.test.mjs` | Python 3 |
| Orange Pi tools (`deploy/reader/`) | In a virtualenv: `pip install -r deploy/reader/setup-requirements.txt`, then `python -m unittest discover -s deploy/reader` | Python 3 |
| Reader firmware and Pi controller | From `firmware/arbor_reader/`: `python3 tools/test_firmware.py`, `tools/test_gateway_trust.py`, `tools/test_provision.py`, `node tools/test_admin_ui.cjs`, `python3 tools/embed_web.py --check`, `python3 controller/test_wifi_controller.py` | Python 3, clang++ (or `CXX`), ArduinoJson 7 (`ARDUINOJSON_SRC`), openssl |
| Load (smoke) | `npm run test:load --prefix backend -- --profile smoke` | PostgreSQL |

- Integration tests create a throwaway database (`..._mvc_test`) per suite and drop it afterwards. They refuse to run if `DATABASE_URL` is set, so they can't hit a shared database by mistake.
- Stripe is never called in tests. Webhooks are signed with Stripe's test helper (`backend/test/helpers/stripeFixtures.ts`).
- `npm run test:db` listens on 127.0.0.1:25436; set `ARBOR_TEST_DB_PORT` to change it.
- **CI and `npm run verify` don't run the firmware and controller tests.** Run them by hand after changing anything in `firmware/` ([firmware README, Tests](../firmware/arbor_reader/README.md#tests)).

### CI workflows (`.github/workflows/`)

| Workflow | Runs on | What it does |
|---|---|---|
| `mvc-verify.yml` | Pull requests touching app, database or deploy code; pushes to `main` | Three lanes: **backend**, **frontend** and **deployment** (Orange Pi tools, AWS tool and lint, RIT server tooling, Docker build). **`verify`** passes only if all three pass |
| `dev-setup.yml` | Every pull request; pushes to `main` | `npm run dev` launcher tests on Ubuntu, Windows and macOS |
| `sponsor-hosting.yml` | Pull requests touching docs or app code; pushes to `main` | Rehearses the sponsor installation (`docs/hosting/verify-ci.sh`) |
| `sql-verify.yml` | Changes to `ddl/` | Applies the legacy DDL scripts and checks table, key and row counts |
| `load-test.yml` | Manual | Longer load profiles |
| `release.yml` | Manual | Team's RIT server only: builds the image and deploys over SSH. Never used for the live site (section 13) |

**Releases:** AWS has no CI gate. A release is a source package, deployed with `npm run aws -- deploy` ([AWS-DEPLOYMENT.md §11](AWS-DEPLOYMENT.md#11-releasing-updates)). The team's RIT server deployer releases only a `main` commit whose `verify`, `sponsor-rehearsal`, `launcher-docker` and three `launcher-unit` checks passed; the `launcher-*` checks are the `npm run dev` launcher tests in `dev-setup.yml` (section 13).

## 10. PostgreSQL

Read the [Database Overview](SPONSOR-DATABASE-OVERVIEW.md) first for what the tables hold. This section is what a developer needs on top of it.

- **Version:** `postgres:16.14-bookworm`, pinned by digest in every compose file and CI job. On AWS, RDS runs PostgreSQL 16 and AWS applies minor updates (`AutoMinorVersionUpgrade` in `deploy/aws/arbor.yaml`).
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

- Files in `database/migrations/` (79) run in **alphabetical filename order**. Some numbers are reused: `010` four times; `035`, `038` and `044` three times; `015`, `016`, `020`, `027`, `030`, `031`, `032`, `033`, `057` and `059` twice. `008` and `025` are missing. **Name a new migration so it sorts after every existing file** (the latest is `062_purchase_roles.sql`).
- Each applied file's SHA-256 is recorded in `app_migration`. Editing an applied file stops the runner with `Migration checksum mismatch: <name>`. Restore the file and add a new migration instead.
- All pending files run in one transaction under an advisory lock. From migration `045` on, a 250 ms lock timeout applies so a migration fails quickly instead of blocking the live site; if it fails with a lock timeout, retry when the site is quiet.
- After the commit, a second phase builds some indexes with `CREATE INDEX CONCURRENTLY`. It is safe to re-run (`migrate.js --finish-online`).
- **On AWS,** `npm run aws -- deploy` checks whether the new release has pending migrations; if it does, it takes an RDS snapshot and applies them before rolling the release out, while the site keeps running. By hand: `sudo arbor migrate <tag>` ([AWS-DEPLOYMENT.md §11](AWS-DEPLOYMENT.md#11-releasing-updates)). A new server won't start on a database that lacks its release's migrations, and the old server keeps running.
- **On the team's RIT server,** the deployer only runs `verify-migrations` and refuses to deploy (`Reviewed migration is required before rollout: <name>`) until someone has run them by hand (section 13).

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

**Stripe runs in test mode unless `STRIPE_MODE=live`.** The mode decides which keys and objects are accepted: at startup (`Studio checkout only accepts a Stripe test key`, or in live mode `STRIPE_MODE=live only accepts a Stripe live key (sk_live_ or rk_live_)`), in the client constructor, and on every Stripe object received (a live object in test mode is `LIVE_PAYMENT_FORBIDDEN`, a test object in live mode `TEST_PAYMENT_FORBIDDEN`). Any other `STRIPE_MODE` value stops startup. Checkout only offers cards. Going live also needs approved live prices and a live-mode webhook ([stripe-requirements.md](stripe-requirements.md#test-and-live-mode)). The AWS tools pass only a test key and never set `STRIPE_MODE`.

Stripe stays off on the studio's site: with test keys, anyone could pay with a test card and get a real membership ([AWS-DEPLOYMENT.md §16](AWS-DEPLOYMENT.md#16-before-launch)).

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

Put the printed `whsec_...` and a test key in `.env.local`, then run `npm run dev`. Requirements and history: [stripe-requirements.md](stripe-requirements.md).

## 12. Email (Brevo or SendGrid)

- Sends through Brevo's HTTP API, or SendGrid's with `EMAIL_PROVIDER=sendgrid`. Messages are queued in `app_notification_outbox` and sent by the background worker (up to 5 attempts each).
- With email off, the startup log says `Email delivery: OFF (signup confirmation cannot be delivered)`. **New sign-ups need email to work.**
- If Brevo refuses the account (bad key, IP not authorised, no credits), the log says so and emails stay queued until it is fixed.
- Brevo accepting a message does not prove delivery. Delivery status is in the `app_notification_delivery_status` view, updated by the Brevo or SendGrid webhook.
- Details: [EMAIL-NOTIFICATIONS.md](EMAIL-NOTIFICATIONS.md).

## 13. The team's RIT server (RLES)

**This section is the team's reference for its own RIT server, not instructions for the studio.** During the project the site ran on an RIT RLES virtual machine behind https://collaboratory.webdev.gccis.rit.edu. The server belongs to the team and is shut down on December 12, 2026. The studio's production site is on AWS: section 14 and [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md). Facts below were checked on the server on November 23, 2026.

The team signs in as `student`, which has no passwordless sudo, so root-owned files (system cron, `/etc/systemd/system`, the root backup folder) can't be read.

### Which database is live

**The live RIT site uses container `arbor-email-db`, database `arbor_email_dev`.** The `_dev` suffix is historical. The containers named `arbor-prod-db`, `arbor-staging-db` and `arbor-dev-db` belong to the September team stack in `/srv/team-arbor` and **do not** back the live site.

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
| `/srv/arbor-full/routing/active.json` | **Which slot is live:** `{release, publicPort, previousPublicPort}`. The server keeps two copies of the app, called slots: green on port 18082 and blue on 28082. A release starts in the idle slot, and traffic moves to it once it passes its checks (blue/green) |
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
- **Check the live version:** `curl -sD - https://collaboratory.webdev.gccis.rit.edu/api/health` shows `x-arbor-release` and `{"data":{"status":"ok","database":"connected"}}`.
- Host nginx on 172.16.0.2:443 and 127.0.0.1:8443 still points at the stopped legacy container and returns 502. Ignore it.

### Services

These are systemd user units of `student`. Lingering is on for that user, so they run without anyone signed in.

| Unit | What |
|---|---|
| `arbor-auto-release.timer` → `.service` | Runs the deployer about every 60 seconds |
| `arbor-daily-backup.timer` → `.service` | Daily database backup at 03:30 (catches up after downtime) |
| `arbor-retire-<sha>-<port>` | Temporary unit that stops the old slot 30 seconds after a release |

The repo copies are in `deploy/` (`arbor-auto-release.*`, `arbor-daily-backup.*`). A root cron job (`/etc/cron.d/arbor-full-backup`) also runs a daily full backup at 03:20.

### Release pipeline

**On the RIT server, merging to `main` is the deploy.** Nothing on GitHub pushes to the server. Every minute the deployer:

1. Reads the latest `main` commit with `git ls-remote`.
2. **CI gate:** requires `verify`, `sponsor-rehearsal`, `launcher-docker` and the three `launcher-unit` checks to have passed on that commit, and the latest `main` runs of `mvc-verify.yml`, `dev-setup.yml` and `sponsor-hosting.yml`. It checks GitHub at most every 4 minutes.
3. **Builds the image** from a clean checkout of that commit (started early, while CI runs, when `prebuild.enabled` exists; held if free disk is under 2 GiB).
4. **Schema gate:** reads `app_migration` in both databases. A migration in the repo that isn't applied stops the release with `Reviewed migration is required before rollout: <file>`; a checksum difference also stops it.
5. **Backs up** both databases into the release folder and checks each dump is readable.
6. **Starts the standby slot** (18082 green or 28082 blue) and smoke-tests it: health, admin sign-in, session, admin users, training catalog, classes, every asset the home page references, and a 401 for an anonymous admin request.
7. Updates the private demo app.
8. **Rechecks** that nothing changed, `PAUSED` is absent, `main` is still this commit and CI is still green.
9. **Switches:** atomically rewrites `routing/active.json`, then repeats the smoke tests through the public URL and requires `x-arbor-release` to match.
10. **Retires** the old slot 30 seconds later (stopped, not deleted).

`status.json` shows the phase: `waiting-for-ci`, `deploying`, `deployed`, `blocked` or `paused`. A failed commit stays `blocked` until a newer commit reaches `main` or an operator runs `auto_release.py --retry`. Details: [AUTO-DEPLOYMENT.md](AUTO-DEPLOYMENT.md), [prewarmed-production-releases.md](prewarmed-production-releases.md).

`.github/workflows/release.yml` (manual, builds to GHCR and runs `deploy/deploy-arbor.sh` over SSH) is an alternative path. It is **not** what deploys the live site.

### Pausing

AWS has no automatic releases, so there is nothing to pause there. On the RIT server:

```sh
touch /srv/arbor-full/auto-deploy/PAUSED      # stop releases (also skips the daily backup)
mv /srv/arbor-full/auto-deploy/PAUSED /srv/arbor-full/auto-deploy/PAUSED.<reason>   # resume
```

Rename rather than delete, so there is a record of why it was paused.

### Applying migrations

On AWS, `npm run aws -- deploy` applies migrations (section 10). The RIT server's deployer never migrates. When a merge adds a migration, the release blocks until an operator applies it:

1. Copy the newest `auto-deploy/migrate_reviewed_*.py` and update it for the new files.
2. Run `prepare`: takes the deployment lock, dumps both databases to `/srv/arbor-backups/release-<date>-<sha7>/`, restores them into a scratch database and rehearses the migration, online phase, grants and verification on the copy.
3. Copy the dumps off the server and verify their checksums.
4. Run `apply` within one hour of `prepare`: applies the pending files in one transaction, records checksums, runs the online phase and grants, then `verify-migrations`.
5. Run `auto_release.py --retry`.

Remember the `prod_read` views (above): column type changes must recreate them in the same transaction, and restored scratch copies lack those roles.

### Backups

AWS backups are RDS backups and snapshots ([AWS-DEPLOYMENT.md §12](AWS-DEPLOYMENT.md#12-backups-and-recovery)). On the RIT server:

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

On AWS, follow [AWS-DEPLOYMENT.md, Restore the database](AWS-DEPLOYMENT.md#restore-the-database). The RIT server has no restore script. To restore its live database from a dump:

1. Pause releases (`PAUSED`) and stop both public slots.
2. Create a new empty database in `arbor-email-db` and `pg_restore --no-owner --no-privileges --exit-on-error` the chosen `arbor_email_dev.dump` into it.
3. Re-apply the grants for `arbor_public_app` and the `prod_read` roles; `--no-owner` dumps don't carry them.
4. Point `PGDATABASE` in `arbor-email-app.env` at the new database, start the slot and check `/api/health`.

Restoring a dump loses every change made after it was taken.

### Rollback

On AWS: `npm run aws -- rollback <tag>` ([AWS-DEPLOYMENT.md §11](AWS-DEPLOYMENT.md#11-releasing-updates)). On the RIT server:

- **Automatic:** any failure before the switch stops the standby and leaves the live slot alone. A failure after the switch puts `routing/active.json` back. An interrupted switch is rolled back on the next run.
- **Manual, app only:** pause releases; start the previous slot with `docker compose -p arbor-public-<color> -f auto-deploy/releases/<old-sha>/public-slot.json up -d --wait`; check it on its local port; write its port back into `routing/active.json`. The previous slot is kept (stopped) after each release.
- **Migrations are forward-only.** There are no down migrations. Leave applied migrations in place when rolling back the app; the old code runs on the newer schema. Restoring a pre-migration dump is the last resort and loses data.
- Before rolling back past migration `057_studio_readers.sql`, turn studio readers off. See [AUTO-DEPLOYMENT.md](AUTO-DEPLOYMENT.md) and [prewarmed-production-releases.md](prewarmed-production-releases.md) for this and for replaying Stripe webhooks after a rollback.

### Troubleshooting the RIT server

| Symptom | Check |
|---|---|
| New merge isn't live | `auto-deploy/status.json`: `waiting-for-ci` (CI still running or failed), `blocked` (see `service.log`, then `--retry`), `paused` (`PAUSED` file exists) |
| Release blocked: `Reviewed migration is required before rollout` | A migration needs applying (Applying migrations, above) |
| `Another deployment owns the lock` | A backup or migration is running; it clears itself |
| Site returns 502 | `routing/active.json` port vs `docker ps`; `curl http://127.0.0.1:<port>/api/health` on the server |

**Never `docker compose up` the whole `arbor-full` project.** `compose.json` no longer matches the running containers; it would recreate the databases' containers and start the old public app.

## 14. Production hosting (AWS)

The studio's production site runs on AWS, following the team's original plan. Steps are in [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md); the stack is [`deploy/aws/arbor.yaml`](../deploy/aws/arbor.yaml). `npm run aws` ([`deploy/aws/arbor-aws.mjs`](../deploy/aws/arbor-aws.mjs)) runs setup, releases and server commands from any computer, and is how an AI agent does the setup; [`deploy/aws/agent-access.yaml`](../deploy/aws/agent-access.yaml) gives it limited permissions.

| | AWS (production) | RLES (team, during the project) |
|---|---|---|
| Website | S3 behind CloudFront | Served by the app |
| API | EC2 (Docker) behind an internal Application Load Balancer, reached through a CloudFront VPC origin | Two app slots behind a custom edge proxy |
| Database | RDS PostgreSQL 16, private subnets, encrypted, verified TLS from the app | PostgreSQL containers on the same VM |
| HTTPS | CloudFront with an ACM certificate | RIT front proxy |
| Secrets | Secrets Manager, rendered into tmpfs on each start | `/srv/arbor-full/*.env`, `*.jwt.key`, `*.private.json` |
| Email | Brevo or SendGrid (the stack's `EmailProvider`) | Brevo |
| Build | CodeBuild from the source package, image in ECR | Built on the VM from `main` |
| Deploy | `npm run aws -- deploy <package>`: build, migrations, then a stack update with the new `ImageTag`; the new server must pass setup and health checks before it replaces the old one | Automatic after CI, blue/green |
| Migrations | Applied by `deploy` after a snapshot (by hand: `sudo arbor migrate TAG`); a release with unapplied migrations refuses to start | Guarded scripts with a rehearsal |
| Backups | RDS automatic backups with point-in-time recovery (14 days), snapshots before migrations | Daily dumps on the same VM |
| Restore | `RestoreFromSnapshot` stack parameter | No script |
| Admin access | Systems Manager Session Manager, no SSH | SSH, team only |

`docs/hosting/` (Docker Compose + Caddy on one Ubuntu server, [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md)) remains as a cheaper single-server alternative.

### How the AWS setup was tested

| Part | How it was checked |
|---|---|
| CloudFormation template | `cfn-lint` (AWS resource specifications) passes |
| Build steps | The CodeBuild commands were run locally: image built from AWS's public image mirror, website extracted, cache rules applied |
| Server tool | Run against stand-ins for RDS (TLS-only PostgreSQL with certificate checks), ECR and the `aws` command: new database, start and health check, rolling update, `migrate` with snapshot, `promote-owner`, restore from both kinds of dump |
| App behind CloudFront | Requests carrying the site's address are accepted, others refused; API responses are never cached; page routing matches the app's own |
| SendGrid | Unit and integration tests, including signed webhooks with real ECDSA P-256 keys |
| `npm run aws` | 31 tests against a stand-in AWS command: setup order, reruns that change nothing, snapshot and migrations before a release, rollbacks, stops for a person, secrets never printed, server commands limited and quoted |
| Agent access | `cfn-lint` passes for `agent-access.yaml`; the policy was checked by hand against every AWS call the tool makes |
| Real AWS account | The full cycle on November 28, 2026, from first setup to removing everything ([AWS-DEPLOYMENT.md §16](AWS-DEPLOYMENT.md#16-before-launch)) |

## 15. Troubleshooting

### Startup

| Message | Fix |
|---|---|
| `relation "app_session" does not exist` | Database not migrated. Run the migrations |
| `The database does not recognize APP_TIME_ZONE <zone>` / `APP_TIME_ZONE must be an IANA time zone name` | Use a zone like `America/New_York` |
| `ARBOR_DB_POOL_MAX must be an integer from 1 to 30` | Fix the value |
| `JWT_SECRET_FILE is required in production.` / `...at least 32 random bytes.` | Point `JWT_SECRET_FILE` at a readable key file of at least 32 bytes. On an existing site keep its key; a new one makes every current access token fail once before browsers renew it |
| `Studio checkout only accepts a Stripe test key` | In test mode (the default) only `sk_test_`/`rk_test_` keys work |
| `STRIPE_MODE=live only accepts a Stripe live key (sk_live_ or rk_live_)` | In live mode only `sk_live_`/`rk_live_` keys work |
| `STRIPE_MODE must be "test" or "live" (leave it unset for test)` | Fix the value, or remove it for test mode |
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
| `... this release has migrations that are not applied yet; for migrations run 'sudo arbor migrate <tag>' ...` (AWS; the stack update fails with "Received FAILURE signal") | The new release's migrations aren't applied. `npm run aws -- deploy` applies them; by hand, run `sudo arbor migrate <tag>` on the running server, then update the stack again. The old server keeps running meanwhile |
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

### Production server (AWS)

| Symptom | Check |
|---|---|
| New release isn't live | `npm run aws -- status`, then the stack's **Events** in CloudFormation |
| Pages load but sign-in and data fail; `/api/health` gives a 504 after 30 seconds | CloudFront can't reach the load balancer: check the stack's **CloudFrontPrefixList** |
| An app error | `npm run aws -- server logs 200`, or CloudWatch log group `/arbor/arbor/app` |

More in [AWS-DEPLOYMENT.md §15](AWS-DEPLOYMENT.md#15-troubleshooting). The team's RIT server has its own table in section 13.

### Never do this to fix a problem

- `docker compose down -v`, reseeding, or running the `ddl/` scripts against a shared or production database.
- Editing an applied migration.
- Regenerating `ACCESS_CARD_HASH_KEY` on a live site.
- Restoring a database backup to undo an app release. On AWS, roll back with `npm run aws -- rollback <tag>` ([AWS-DEPLOYMENT.md §11](AWS-DEPLOYMENT.md#11-releasing-updates)).
- Deleting the AWS stack without first copying the card key; its secrets are deleted at once ([AWS-DEPLOYMENT.md, Removing everything](AWS-DEPLOYMENT.md#removing-everything)).
- Clearing **RestoreFromSnapshot** after a restore; it replaces the restored database with an empty one ([AWS-DEPLOYMENT.md §12](AWS-DEPLOYMENT.md#restore-the-database)).
