# Run the app locally

Use this instead of copying environment commands from Discord. The commands are
identical in Mac Terminal and Windows PowerShell. Start in the repository root.

## Before starting

- Install Node **24 LTS** (`node -v`) and Docker Desktop with Compose v2; start Docker.
- With nvm: run `nvm install` then `nvm use` from the repository root (`.nvmrc` selects 24.22.1). On Windows, install Node 24 LTS (24.22.1 or newer) or use your Windows version manager. Node 22 and Node 25 or newer are not supported.
- After switching Node versions, run `npm ci --prefix backend` and `npm ci --prefix frontend` to reinstall dependencies.
- Use your working branch with the current main changes incorporated. Save your work
  before updating branches. Do not reset your files to follow this guide.
- Stop old local backend/Vite processes using ports **8080** and **5173**.

## Normal frontend work

```sh
npm run dev
```

The command installs dependencies when needed, starts a dedicated local database,
initializes/migrates it, and starts the backend and Vite with hot reload.
Open **http://localhost:5173**. Use **Member demo** or **Admin demo**.
Save frontend edits to see them automatically; no Docker rebuild is needed.

Real email is OFF. New signup records can be created for UI testing, but they
cannot complete confirmation in this mode. Use demo accounts to get into the app.
No SSH connection, shared DB password, or API key is required.

## Test signup and real email

1. Copy `.env.example` to `.env.local` in your editor (at the repository root).
2. Put the team's authorized Brevo key in `BREVO_API_KEY`, or set
   `EMAIL_PROVIDER=sendgrid` and put a SendGrid key in `SENDGRID_API_KEY`. Do not
   commit/share this file or put the key in frontend code. The launcher does not
   print the key.
3. Stop `npm run dev` with Ctrl+C, then run:

```sh
npm run dev:email
```

Open **http://localhost:5173**. Register with an inbox you control; allow about a
minute for the worker, check spam, then open the confirmation link **on this same
computer**. Resend confirmation if the link expires. Demo login is OFF.
This is real sending, not a simulated inbox. Do not use someone else's address
without their permission.

The email mode has its own database and persistent signing key. Demo signups do
not appear in it, and switching modes cannot flush old demo emails to real people.
Create your test account again in email mode. The key in `.env.local` is explicitly
required; inherited shell API keys are not used. Sender defaults are in the example.

Links in these emails point to localhost, so they only work on this computer. For
other recipients, use a deployed site ([Backend guide §13](BACKEND-GUIDE.md#13-the-teams-rit-server-rles),
[AWS deployment](AWS-DEPLOYMENT.md)). Provider acceptance is not proof of inbox
delivery; check the Brevo or SendGrid logs when investigating.

## What runs where

- Browser/Vite: **5173** (strict; startup fails if occupied).
- Backend API: **8080**; health check: http://localhost:8080/api/health.
- Demo DB: **25434**, database `arbor_mvc_dev`, Compose project `arbor-team-demo`.
- Email-test DB: **25435**, database `arbor_email_mvc_dev`, project `arbor-team-email`.
- Both use local role `arbor_mvc`; isolated synthetic-data databases only.
- Every copy of the project on this computer shares these databases. `ARBOR_DEV_DB=<name> npm run dev`
  gives one copy its own (its own Compose project and port); `ARBOR_DEV_DB=<name> npm run dev:stop -- --remove-db`
  deletes it. See [Get Started](GET-STARTED.md#set-up).

These are separate from the older Docker demo DB on 25432 and shared SSH DB on
15432. The launcher does not touch either. Ctrl+C, or `npm run dev:stop` from
another terminal, stops API/Vite, leaving the local database and its volume intact.
Run the same command to resume.

`.env.local` supplies the Stripe test settings (`STRIPE_TEST_SECRET_KEY`,
`STRIPE_STUDIO_WEBHOOK_SECRET`) in both modes, and the email settings in email mode
only. Stripe values go to the backend, never to Vite. Ports, origins, mode and DB
settings are controlled by the launcher so stale shell variables cannot select the
shared database. Direct backend commands use their own shell configuration; they do
not load this file. Stripe setup for local testing is in [Backend guide §11](BACKEND-GUIDE.md#local-testing).

## Full Docker preview (optional)

```sh
docker compose -f compose.mvc.yml up --build --wait
```

Open **http://localhost:8081**. This is the older self-contained demo, not the Vite
hot-reload setup; source changes need a rebuild. It does not load `.env.local` or
send real email. Do not mix its URL with the launcher instructions above.

## If something fails

- Docker unavailable: start Docker Desktop and check `docker info`.
- Port busy: stop your old backend/Vite terminal; don't accept a different Vite port.
- Setup/migration failure: startup stops. Share the error, not environment values.
- Can't log in: check backend output and `/api/health`; select demo buttons in demo
  mode. Email-mode accounts must be confirmed first.
- Email not arriving: check startup says real email ON, then use resend. Check the
  Brevo or SendGrid logs and backend worker errors. Do not keep re-registering the same address.
- Do not delete volumes or run destructive DDL to fix a generic request error.

Run every check CI runs with `npm run verify` ([Get Started §4](GET-STARTED.md#4-check-your-work)).
Focused launcher tests: `npm run test:dev`. No email is sent by these tests.

## Lint and formatting

CI runs `npm run lint` in `backend/` and `frontend/` (ESLint) and fails on any error.
Run it before you push; warnings, mostly older uses of `any`, don't fail the build.

Prettier is set up (`.prettierrc.json` at the repo root) but not enforced, because
reformatting every file at once would conflict with work in progress. Format the files
you change: `npm run format -- src/path/to/file.ts`, or turn on format-on-save in
your editor. Vendored `reactbits/` components, SQL and docs are excluded.
