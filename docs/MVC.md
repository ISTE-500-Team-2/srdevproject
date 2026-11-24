# Collaboratory MVC structure

ARBOR is a React frontend and an Express 5 + TypeScript API over PostgreSQL 16. This page describes how the backend code is layered and the booking rules the original MVC slice introduced. For the full API, sign-in, permissions, configuration and operations, read the [Backend guide](BACKEND-GUIDE.md). To run the code, read [Get Started](GET-STARTED.md).

## Architecture

```mermaid
flowchart LR
  V[React pages and AuthContext] -->|same-origin JSON API| R[Express routes and middleware]
  R --> C[Controllers]
  R --> F[Feature modules with their own routers]
  C --> S[Services]
  C --> M[Models]
  S --> M
  F --> D
  M -->|parameterized SQL| D[(PostgreSQL 16)]
```

- **View:** `frontend/src/pages`, components, typed API contracts and request hooks. No SQL, database credentials or trusted roles live in the browser.
- **Routes:** `backend/src/routes.ts` wires every `/api` endpoint and mounts the feature modules. Routes declare authentication, permission and CSRF checks.
- **Controllers:** `backend/src/controllers` has eight: Auth, Equipment, Member, NotificationPreferences, Reservation, Room, Staff and WaiverRecords. They turn validated HTTP input into service or model calls and response objects.
- **Services:** `backend/src/services` holds business rules that span several models, including `AccessService`, `ReservationService`, `StaffService`, `RecoveryService`, `SignInChangeService` and the waiver services. Concurrent bookings lock the equipment or room row before checking availability; a database exclusion constraint also rejects overlapping writes.
- **Models:** `backend/src/models` (and `models/staff/`) own persistence and queries. `backend/src/db.ts` owns connections and transactions.
- **Feature modules:** newer features define their own router and run SQL directly instead of using the controller/service/model layers. Examples: `billing/` (Stripe memberships, day passes, equipment checkout, refunds), `studios/` (studio rentals and the Stripe webhook), `confirmation/` (sign-up confirmation, password reset, email change), `notifications/` (email outbox and delivery webhooks), `trainingClasses.ts`, `classManagement.ts`, `certifications.ts`, `minorSupervision.ts`, and the reader modules (`deviceAccess.ts`, `readerSetup.ts`, `readerManagement.ts`, `accessCards.ts`, `readerHealth.ts`). See [Backend guide §2](BACKEND-GUIDE.md#2-source-layout).

## What the original slice added

These features came with the first MVC branch and still work the same way:

- Sign-in with server-derived roles. Typing `admin` in an email or changing local storage never grants privileges.
- Equipment catalog from PostgreSQL, with eligibility explanations.
- Create, list and cancel your own reservations, with membership/day-pass, certification, waiver and equipment-status checks at booking time.
- Waiver signing against the current version, with a stored signature time.
- Web check-in, which validates access and current waivers, then records the user, time and location.

Everything added since (staff workspace, Stripe test-mode payments, email, password reset, classes, studio rentals, reports, card readers) is described in the [Backend guide](BACKEND-GUIDE.md).

## Data compatibility and rules

`database/migrations/001_mvc.sql` is additive. It preserves existing identifiers and adds sequence defaults, session storage, equipment display fields, waiver activation flags, indexes and overlap protection. The migration runner is transactional, serializes migrations and records checksums; see [Backend guide §10](BACKEND-GUIDE.md#10-postgresql).

The team schema uses timestamp-without-time-zone columns. The application writes and reads them as **UTC**. Day-pass validity is evaluated by calendar day in `APP_TIME_ZONE` (default `America/New_York`). Intervals are half-open: a booking may start exactly when another ends.

Booking rules:

- An active membership or a valid day pass must cover the entire reservation.
- Reservations are whole hours, 1 to 24.
- Only equipment or rooms with status `available` can be booked. Status values are lower-case.
- An equipment certification must remain current through the reservation end.
- If equipment requires waivers, all current required policies must be signed. Check-in always requires them. The latest effective version of each policy is the current one; a new version needs a new signature.
- Instructors cannot create reservations (see [Roles and permissions](rbac.md)).
- Equipment with an hourly rate is paid through Stripe Checkout in test mode, or recorded as a front-desk payment when Stripe is off or staff book it. See [Equipment reservation payments](equipment-payments.md).
- Web check-in is self-reported; it does not prove physical presence. Card readers are a separate path ([Hardware guide](HARDWARE-GUIDE.md)).
- Sample waiver text in development databases is a fixture, not the studio's legal agreement.

Before migrating a populated database, take a backup and reconcile existing status names and timestamp semantics. Duplicate case-insensitive emails, duplicate signed waivers, invalid reservation windows or overlapping active reservations make migration 001 fail and roll back. Do not delete or rewrite records to make it pass. Plaintext passwords stored in the database never authenticate.

## API conventions

Responses use `{ "data": ... }`, or `204` with no body. Errors use `{ "error": { "code": ..., "message": ... } }`. The full route table is in [Backend guide §3](BACKEND-GUIDE.md#3-api-organization). Sign-in tokens are described in [JWT authentication](JWT-AUTH.md).

`ENABLE_DEMO_LOGIN=true` adds the one-click demo accounts for local development. It is off by default, refused when `NODE_ENV=production`, and refused when real email is on.

## Running and testing

- **Local development:** `npm run dev`. See [Get Started §3](GET-STARTED.md#3-run-the-site-on-your-computer) and [Run the app locally](LOCAL-DEVELOPMENT.md).
- **Self-contained Docker demo:** `docker compose -f compose.mvc.yml up --build --wait`, then open http://localhost:8081. Its database is published on 127.0.0.1:25432 with trust authentication, so use it only with synthetic data. `docker compose -f compose.mvc.yml down` stops it and keeps its data and signing-key volumes.
- **Tests:** `npm run verify`. See [Get Started §4](GET-STARTED.md#4-check-your-work). Integration suites create uniquely named `_mvc_test` databases and drop only those.
- **Production:** [Backend guide §13](BACKEND-GUIDE.md#13-production-deployment-rles-server) covers the RLES server used during the project; [AWS deployment](AWS-DEPLOYMENT.md) covers the studio's own hosting.

Primary implementation references: [Express 5 routing](https://expressjs.com/en/guide/migrating-5/), [node-postgres transactions](https://node-postgres.com/features/transactions), [PostgreSQL range constraints](https://www.postgresql.org/docs/16/rangetypes.html).
