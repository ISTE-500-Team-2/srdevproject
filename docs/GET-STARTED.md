# Get Started with ARBOR

**For:** anyone opening this project for the first time, and the AI coding agents they work with  
**Prepared by:** Team ARBOR · RIT Senior Development Project

ARBOR is The Collaboratory's member website and staff workspace: memberships, reservations, waivers, classes, payments and NFC card readers.

## Contents

1. [Pick your path](#1-pick-your-path)
2. [Install the tools](#2-install-the-tools)
3. [Run the site on your computer](#3-run-the-site-on-your-computer)
4. [Check your work](#4-check-your-work)
5. [Find your way around](#5-find-your-way-around)
6. [Working with an AI agent](#6-working-with-an-ai-agent)
7. [Instructions for agents](#7-instructions-for-agents)
8. [When something goes wrong](#8-when-something-goes-wrong)

## 1. Pick your path

| I want to… | Go to |
|---|---|
| See the site running on my computer | [§3](#3-run-the-site-on-your-computer) (about 5 minutes) |
| Change the code | §3, then [§4](#4-check-your-work) and the [Backend guide](BACKEND-GUIDE.md) |
| Hand the work to an AI coding agent | [§6](#6-working-with-an-ai-agent) |
| Host the site for the studio | [AWS deployment](AWS-DEPLOYMENT.md). Recommended: an AI agent runs it ([§2 there](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended)) |
| Set up or repair a card reader | [Hardware guide](HARDWARE-GUIDE.md). Recommended: with an AI agent ([how](HARDWARE-GUIDE.md#setting-up-with-an-ai-agent)) |
| Understand the source package and what's missing | [Source handoff](SOURCE-HANDOFF.md) |
| Understand the data | [Database overview](SPONSOR-DATABASE-OVERVIEW.md) |

You don't need any passwords, keys or server access for §2–§4. Everything runs on your computer with sample data.

## 2. Install the tools

| Tool | Version | Check with |
|---|---|---|
| Node.js | 24.22.1 or newer in the 24 line (not 22, not 25+) | `node -v` |
| Docker | Docker Desktop (Mac, Windows) or Docker Engine with Compose v2 (Linux), running | `docker info` |
| Git | any recent | `git --version` |
| Python 3 | 3.10+ (`npm run verify` needs it in every mode; `--full` also needs `python3 -m venv`) | `python3 --version` |

With [nvm](https://github.com/nvm-sh/nvm), run `nvm install && nvm use` in the project folder; `.nvmrc` picks the right Node. On Windows, use WSL 2 for the test command in §4; `npm run dev` also works in PowerShell.

Get the code: unzip the source package and `cd` into it. `VERSION.txt` names the commit it was built from. With access to the team's GitHub repository, ISTE-500-Team-2, you can clone it instead:

```sh
git clone https://github.com/ISTE-500-Team-2/srdevproject.git
cd srdevproject
```

## 3. Run the site on your computer

```sh
npm run dev
```

The first run takes a few minutes. It installs packages, starts a private PostgreSQL database in Docker, creates the tables and sample data, then starts the API and the website.

When it prints `API: http://localhost:8080 | Frontend: http://localhost:5173`, open **http://localhost:5173** and choose **Member demo** or **Admin demo**. Edits to the code reload the page automatically.

Ctrl+C (or `npm run dev:stop` from another terminal) stops the site. The sample database keeps its data; `npm run dev` picks up where you left off.

Real email is off in this mode. To try sign-up with real email, see [LOCAL-DEVELOPMENT.md](LOCAL-DEVELOPMENT.md#test-signup-and-real-email).

## 4. Check your work

```sh
npm run verify
```

This runs the same checks GitHub runs on pull requests that change app, database or deploy code: builds, type checks, unit tests, the deployment-script tests, and the integration tests against a throwaway PostgreSQL database that it starts and removes. It prints one line per check and a summary. Full output for each check is in `.local/verify/`. It takes about 3 minutes on a fast computer and longer on a laptop, plus a few minutes the first time while packages install.

| Command | Use it when | Needs Docker |
|---|---|---|
| `npm run verify` | Before every commit or pull request | Yes |
| `npm run verify -- --quick` | Fast feedback while working (about 1 minute) | No |
| `npm run verify -- --full` | You changed `deploy/`, `Dockerfile` or the AWS stack | Yes |

`--full` adds the Orange Pi gateway tests, a Docker image build with a sign-in test, and lint checks for the AWS template and server tool. GitHub also runs a few hosting rehearsals that only work on its own machines; those run automatically on the pull request.

Run one `npm run verify` at a time on a computer, even from different copies of the project: every run uses the same test database container, `arbor-verify-db`, and the run that started it removes it when it finishes, even if another run is still using it.

## 5. Find your way around

| Folder | What's there |
|---|---|
| `backend/src/` | Node/Express API: `routes.ts` wires endpoints; `controllers/` read requests; `services/` hold the rules; `models/` hold the SQL |
| `backend/test/` | Unit tests; `integration/` runs against a real database |
| `frontend/src/` | React website: `pages/`, `components/`, `lib/api.ts` for API calls |
| `frontend/test/integration/` | Browser-flow tests against the real API and database |
| `database/migrations/` | Numbered schema changes, applied in order |
| `deploy/aws/` | AWS CloudFormation stack and server tool |
| `deploy/reader/`, `firmware/` | Orange Pi gateway and card reader firmware |
| `scripts/` | `npm run dev`, `npm run verify`, source packaging |
| `docs/` | All guides |

[CODE-GUIDE.md](CODE-GUIDE.md) maps each feature to its files and lists the rules the code depends on.

## 6. Working with an AI agent

**We recommend an AI coding agent for both development and setup**, such as Claude Code, Codex, Cursor or GitHub Copilot. It stops where a person is needed:

- **Code:** it sets itself up, runs the site, tests its changes and reports back. You need Node, Python 3 and Docker installed and Docker running. It needs no keys or accounts.
- **Hosting on AWS:** it sets up the whole site with `npm run aws`, releases updates and runs the server. You give it limited AWS access and answer a few questions. See [AWS-DEPLOYMENT.md §2](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended).
- **Card readers:** with a reader plugged into the computer, it can flash the firmware and walk you through the rest. See [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md#setting-up-with-an-ai-agent).

**How the agent finds its instructions.** `AGENTS.md` in the project root sends agents to [§7](#7-instructions-for-agents). Most agents read that file on their own; Claude Code reads `CLAUDE.md`, which points to the same place.

**A prompt to start with:**

> Read AGENTS.md and docs/GET-STARTED.md §7. Run `npm run verify` and tell me if anything fails. Then [describe the change you want]. When you're done, run `npm run verify` again and summarize what you changed and what the checks showed.

**What to keep away from an agent.** For code work it doesn't need, and shouldn't get, any keys, the RIT server, the live database or the Orange Pi. For hosting, give it the limited AWS access in [AWS-DEPLOYMENT.md §2](AWS-DEPLOYMENT.md#give-the-agent-limited-access), never your administrator sign-in. Give keys as files, never in the chat. Deleting anything, restoring backups and decisions about real member records stay with a person; the agent asks first.

**What an agent can't check on its own.** Whether a real email arrived, whether a real card payment went through, and what a physical reader does. Ask the agent to tell you plainly when a change touches one of these.

## 7. Instructions for agents

This section is written for AI coding agents. Follow it exactly.

### Set up

1. Check tools: `node -v` must be 24.22.1 or newer and below 25; `docker info` must succeed. If Node is wrong and nvm is available, run `nvm install && nvm use`. If Docker isn't running, tell the user; you can still use `npm run verify -- --quick`.
2. Pick a name for your own sample database, such as `agent-` plus a short form of your branch name (lowercase letters, digits and dashes only, starting with a letter or digit, at most 31 characters), and put `ARBOR_DEV_DB=<that name>` in front of every `npm run dev` and `npm run dev:stop`, as the commands below do. Without it, every copy of the project on the computer shares one database, and your new migrations reach the one people use. Only one copy's site can run at a time, because they all use ports 8080 and 5173.
3. Run `npm run verify` once before changing anything, so you know which failures (if any) were already there. It always uses its own throwaway database, so it's safe in any copy. Don't run two at once on one computer, even from different copies: they share the test database container `arbor-verify-db`, and the run that started it removes it when it finishes.
4. A copy from the source zip has no `.git` folder. Make it a git repository: `git init && git add -A && git commit -m "Source package"`. If the copy isn't on a branch (`git status` says "Not currently on any branch"), create one before you commit: `git switch -c <short-name>`.

Don't run `npm ci` or `npm install` yourself unless a check tells you to. `npm run dev` and `npm run verify` install packages when the lockfiles change.

### Run the site

`npm run dev` runs until stopped. Start it in the background and wait for it:

```sh
mkdir -p .local
ARBOR_DEV_DB=agent-<name> npm run dev > .local/dev.log 2>&1 &
for i in $(seq 1 120); do curl -sf http://localhost:5173/api/config >/dev/null && break; sleep 2; done
curl -sf http://localhost:8080/api/health
```

If the loop ends without success, read `.local/dev.log`.

Stop the site with `ARBOR_DEV_DB=agent-<name> npm run dev:stop`. It shuts down the API and the website and frees ports 8080 and 5173; your database keeps its data for next time. When you've finished the task, `ARBOR_DEV_DB=agent-<name> npm run dev:stop -- --remove-db` stops the site and deletes your database (never the shared one). Don't stop the site with `kill` on the npm process: npm doesn't pass the signal on, and the API and website keep running.

Files in `.local/` (logs, saved sign-ins, test output) are ignored by git. Leave them.

In a browser, open http://localhost:5173 and click **Member demo** or **Admin demo**.

From the command line, sign in as the demo admin (or `"member"`) and call the API:

```sh
curl -sf -X POST http://localhost:8080/api/auth/demo \
  -H 'Content-Type: application/json' -d '{"role":"admin"}' > .local/session.json
TOKEN=$(node -p 'require("./.local/session.json").data.accessToken')
CSRF=$(node -p 'require("./.local/session.json").data.csrfToken')
curl -sf http://localhost:8080/api/me/overview -H "Authorization: Bearer $TOKEN"
```

Requests that change data (POST, PUT, PATCH, DELETE) also need `-H "X-CSRF-Token: $CSRF" -H 'Content-Type: application/json'` and a JSON body. The token lasts 15 minutes; sign in again when you get a 401. Endpoints are wired in `backend/src/routes.ts`, which also mounts the feature route modules it imports (`billing/routes.ts`, `trainingClasses.ts` and others). Routes are written without the `/api` prefix, so search for `"/health"`, not `/api/health`. Reader, gateway and webhook routes (`/api/devices/*`, `/api/webhooks/*`) are mounted in `backend/src/app.ts`, with the `/api` prefix.

### Test

| What | Command |
|---|---|
| Everything, before you report back | `npm run verify` |
| Fast, no Docker | `npm run verify -- --quick` |
| You changed `deploy/`, `Dockerfile` or `deploy/aws/` | `npm run verify -- --full` |
| You changed `firmware/` | The host-side tests in [HARDWARE-GUIDE.md §5](HARDWARE-GUIDE.md#build) (`npm run verify` doesn't run them) |
| One backend unit test | `cd backend && npx tsx --test test/permissions.test.ts` |
| One frontend unit test | `cd frontend && npx vitest run src/lib/analytics.test.ts` |
| One integration test | `npm run test:db`, then the command it prints; `npm run test:db -- stop` when done. The test database listens on 127.0.0.1 only and needs no password |

When a check fails, `npm run verify` prints the end of its log and the log's path in `.local/verify/`. Read the log before changing code.

Add or update tests with every behavior change:

- Backend code that reads or writes the database (most endpoints): an integration test in `backend/test/integration/`. Each file creates and drops its own database; copy the setup from a neighboring file.
- Backend logic that doesn't touch the database: a unit test in `backend/test/`. Both use `node:test`.
- Website: a Vitest and Testing Library test next to the component (`*.test.tsx`), or in `frontend/test/integration/` for a flow that needs the real API.

### Rules

- **Never connect to anything outside this computer** for development and tests: no RIT server (RLES, `arbor_email_dev`), no Orange Pi, no AWS, no Stripe, Brevo or SendGrid with real keys. Use only the local Docker databases. Two exceptions, only when the person asks: setting up or running the AWS hosting ([AWS-DEPLOYMENT.md §3](AWS-DEPLOYMENT.md#3-instructions-for-agents)), and setting up readers or the Orange Pi ([HARDWARE-GUIDE.md](HARDWARE-GUIDE.md#instructions-for-agents)).
- **Never run the `ddl/` scripts** against any database you didn't just create. They drop and recreate tables.
- **Never edit an existing file in `database/migrations/`**, not even a comment: the migration runner checks each file's exact contents. To change the schema, add a new file whose name sorts after every existing one (files run in alphabetical order; some numbers appear twice, which is fine), e.g. `063_short_description.sql`, and a test for it.
- **Keep the database design.** The members table is `"user"`: singular and quoted. Don't rename tables or columns to fit a naming convention, and change the schema only through a new migration.
- **Check permissions in the API.** Every new endpoint needs a permission check like its neighbors (`permit(...)` in `routes.ts`; see [BACKEND-GUIDE.md §5](BACKEND-GUIDE.md#5-permissions)). Hiding a button in the website doesn't stop anyone.
- **Keep the settled design:** PostgreSQL, JWT sign-in, and readers that reach the API only through the Orange Pi gateway. Don't replace any of these unless the project owner asks.
- **Treat sample prices, waiver text and policies as placeholders.** The studio approves the real ones.
- **Never commit secrets.** `.env.local` and `.local/` are ignored by git; keep keys there. Nothing in development needs a real key.
- **Don't switch payments to live mode** (`STRIPE_MODE=live`) unless the studio asks: it takes real card payments. Development uses test keys only.
- Pass the transaction client through to models and email queueing, so related changes commit together. [CODE-GUIDE.md](CODE-GUIDE.md#constraints-to-preserve) lists the other rules the code depends on.
- Work on a branch, never directly on `main` (a copy from the source zip needs `git init` first, as in Set up step 4). Pull requests that change app, database or deploy code must pass the `verify` check on GitHub.
- Report honestly. Say which checks you ran and paste the summary from `npm run verify`. If you couldn't run something (no Docker, or it needs hardware, real email, real payments or an AWS account), say so instead of claiming it works. For readers, name the step you actually saw: the card was read, the gateway answered, or the API allowed it. Each one is separate, and none proves the next.

### Where to read more

| Task | Read |
|---|---|
| API, sign-in, permissions, configuration | [BACKEND-GUIDE.md](BACKEND-GUIDE.md) |
| Which file does what | [CODE-GUIDE.md](CODE-GUIDE.md) |
| Database tables | [SPONSOR-DATABASE-OVERVIEW.md](SPONSOR-DATABASE-OVERVIEW.md) |
| AWS stack (`deploy/aws/`) | [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md) |
| Readers, gateway, firmware | [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md) |

## 8. When something goes wrong

| Problem | Fix |
|---|---|
| `Port 8080 is already in use` (or 5173) | An earlier `npm run dev` is still running, in this copy of the project or another one. Stop it there with Ctrl+C or `npm run dev:stop`, then try again. An agent should ask before stopping a site it didn't start |
| `npm run verify` says `Docker is not running`, or `npm run dev` prints Docker's own error (such as `Cannot connect to the Docker daemon`) followed by `Setup stopped: docker exited with code 1` | Start Docker (Docker Desktop, or the Docker service on Linux) and wait until `docker info` works |
| `Install Node 24.22.1 or newer` | Run `nvm install && nvm use`, or install Node 24 LTS |
| Test database won't start on port 25436 | Something else uses that port. Run with `ARBOR_TEST_DB_PORT=25499 npm run verify` |
| `ECONNREFUSED 127.0.0.1:25436` partway through `npm run verify` | Another `npm run verify` on this computer started the shared test database, finished and removed it. Wait until `docker ps` no longer lists `arbor-verify-db`, then run it again |
| Packages look broken after switching branches | Delete `.local/backend-dependencies` and `.local/frontend-dependencies`, then rerun; packages reinstall |
| Demo buttons missing | You're in email mode (`npm run dev:email`). Use `npm run dev` |
| `npm run dev` stops with `Migration checksum mismatch` | Another copy or branch applied a different version of that migration to the shared sample database. Use your own: `ARBOR_DEV_DB=<short-name> npm run dev` |
| A frontend test fails once, then passes when rerun | A few interface tests are timing-sensitive on a busy computer. Rerun `npm run verify`; if the same test fails twice, treat it as a real failure. Either way, name the test in your report |
| A check fails that you didn't touch | Run `npm run verify` on `main` to see whether it fails there too, and report it |

More: [LOCAL-DEVELOPMENT.md](LOCAL-DEVELOPMENT.md) and [BACKEND-GUIDE.md §15](BACKEND-GUIDE.md#15-troubleshooting).
