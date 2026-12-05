# ARBOR Source Handoff

**For:** the team, and whoever maintains ARBOR for the studio  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Package:** `arbor-source-handoff-01-<commit>.zip`. `VERSION.txt` inside it gives the exact commit and build date.

This package is the complete ARBOR source as of the commit in `VERSION.txt`: website, backend, database migrations, deployment tooling, reader firmware and Orange Pi gateway code. It contains no passwords, keys, member data or backups.

## 1. Check the package

```sh
sha256sum -c arbor-source-handoff-01-<commit>.zip.sha256
unzip arbor-source-handoff-01-<commit>.zip
cat arbor-source-handoff-01-<commit>/VERSION.txt
```

On a Mac, check the zip with `shasum -a 256 -c arbor-source-handoff-01-<commit>.zip.sha256`.

This package is the handoff copy of the code, and `VERSION.txt` names the commit it was built from. The team's GitHub repository, ISTE-500-Team-2 (https://github.com/ISTE-500-Team-2/srdevproject), holds the project's history.

To build a package from any commit, run `scripts/package-source.sh <label> <commit>` in a git clone of the repository. It writes the zip and its `.sha256` file to `.local/handoff/`.

## 2. What's inside

| Folder | Contents | Guide |
|---|---|---|
| `backend/` | Node/Express API, background jobs, tests | [BACKEND-GUIDE.md](BACKEND-GUIDE.md) |
| `frontend/` | React website, tests | [frontend/README.md](../frontend/README.md) |
| `database/migrations/` | 80 versioned schema changes | [SPONSOR-DATABASE-OVERVIEW.md](SPONSOR-DATABASE-OVERVIEW.md) |
| `ddl/` | Original base schema and sample data (destructive; new databases only) | [BACKEND-GUIDE.md §10](BACKEND-GUIDE.md#10-postgresql) |
| `deploy/aws/` | AWS CloudFormation stack and server tool | [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md) |
| `docs/hosting/` | Single-server alternative: Docker Compose, Caddy, `arbor.sh` helper | [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md) |
| `deploy/` | RIT server release tooling; `deploy/reader/` is the Orange Pi gateway code | [BACKEND-GUIDE.md §13](BACKEND-GUIDE.md#13-the-teams-rit-server-rles) |
| `firmware/arbor_reader/` | Reader firmware 1.9.1. `dist/1.9.1/` holds prebuilt images for the big reader (ESP32 + PN532), the Obsidian board and the development-only mini reader | [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md) |
| `hardware/obsidian/` | Obsidian reader board: the order package for JLCPCB (order instructions, manufacturing files, documentation, renders, 3D model) and the editable KiCad 10 design | [HARDWARE-GUIDE.md §10](HARDWARE-GUIDE.md#10-obsidian-board) |
| `hardware/case/` | 3D-printable cases for the reader and the Orange Pi (`.stl` and `.3mf`) | [hardware/case/README.md](../hardware/case/README.md) |
| `hardware/orange-pi-image/` | Earlier Orange Pi image build and kiosk, kept from development | — |
| `scripts/` | `npm run dev`, `npm run verify` and `package-source.sh` | [GET-STARTED.md](GET-STARTED.md) |
| `docs/` | All documentation, acceptance records, printable guides in `docs/print/` | — |
| `.github/workflows/` | Checks GitHub runs on pull requests and on `main` | [BACKEND-GUIDE.md §9](BACKEND-GUIDE.md#9-testing-and-ci) |
| Root files | `package.json` (the `npm run` commands), `Dockerfile`, `compose.*.yml`, `.env.example`, `AGENTS.md` and `CLAUDE.md` (instructions for AI agents), `.nvmrc` | [GET-STARTED.md](GET-STARTED.md) |

### Not in the package

The package holds everything the studio needs. With it, the team hands over one assembled ESP32 reader (running the team's demo firmware) and the Orange Pi 4 Pro with a blank microSD card. Their keys and backups stay with the team: the studio sets up the Pi and adds the reader from scratch ([HARDWARE-GUIDE.md §6](HARDWARE-GUIDE.md#6-orange-pi-gateway) and [§7](HARDWARE-GUIDE.md#7-adding-a-reader)), and builds any more readers the same way.

| Item | Where it is now |
|---|---|
| GitHub repository access or transfer | The team's `ISTE-500-Team-2` organization on GitHub |

## 3. Setting it up

| Goal | Follow |
|---|---|
| **Start here**, or hand the code to an AI coding agent | [GET-STARTED.md](GET-STARTED.md) |
| Run it on a laptop to look around | `npm run dev` ([BACKEND-GUIDE.md §8](BACKEND-GUIDE.md#8-local-installation)). Needs Node 24 and Docker. Sample data only |
| **Host it for the studio on AWS** | [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md): one CloudFormation stack (S3 + CloudFront, EC2 behind a load balancer, RDS). **Recommended: let an AI agent run the setup** with `npm run aws` ([§2](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended)); manual steps are included |
| Host it on one cheaper server instead | [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md) (Docker Compose on Ubuntu) |
| Readers and gateway | [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md) |

Upload this package unchanged as `source/arbor-source.zip`: the AWS build reads `VERSION.txt` to name the release.

## 4. Setting up on AWS

During the project a demonstration copy ran on RIT's RLES server, which the team won't control after December 12, 2026. It only held test and demonstration accounts, so no records move: the studio's AWS site starts with a new database (`DatabaseSetup=new`). [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md) covers the setup step by step; with an agent, `npm run aws -- deploy` runs steps 1–2 and stops for the parts that need a person (DNS, keys). In short:

1. **First pass** of the stack (network, database, build pipeline), then **build** the release from this package.
2. **Second pass** with the release tag: servers, load balancer, CloudFront. The server creates the ARBOR schema and starting catalog in the empty database, then starts.
3. **Connect** email (Brevo or SendGrid) and point the domain at CloudFront. Stripe stays off; a developer connects it only on a test site.
4. **Card readers** (optional), once the site is running: set up a new Orange Pi gateway and build the readers ([HARDWARE-GUIDE.md §6](HARDWARE-GUIDE.md#6-orange-pi-gateway) and [§7](HARDWARE-GUIDE.md#7-adding-a-reader)), each pointed at the stack's **SiteUrl**.

Nothing is copied from the RIT server, its database or its keys: the card key, the sign-in (JWT) key and the database password are generated by the stack, the email and Stripe keys come from the studio's own accounts (the team's Brevo, Stripe and RIT accounts stay with the team), and the studio's own readers and cards are added on the new site.

## 5. Recovery

| Situation | What to do | Details |
|---|---|---|
| Bad release | `npm run aws -- rollback <previous tag>`, or update the stack with the previous `ImageTag`; leave the database alone | [AWS-DEPLOYMENT §11](AWS-DEPLOYMENT.md#11-releasing-updates) |
| Lost or damaged data | Rebuild the database from a snapshot or a point in time with `RestoreFromSnapshot` | [AWS-DEPLOYMENT §12](AWS-DEPLOYMENT.md#12-backups-and-recovery) |
| App server fails | Replaced automatically by its Auto Scaling group | [AWS-DEPLOYMENT §1](AWS-DEPLOYMENT.md#1-what-gets-built) |
| JWT key exposed | In **Secrets Manager → `arbor/jwt-signing-key` → Retrieve secret value → Edit**, replace the plaintext with a new random value of 64 letters and digits, save, then run `npm run aws -- server restart`. Access tokens signed with the old key stop working at once; sessions continue, because signed-in browsers get a new access token with their refresh token | [AWS-DEPLOYMENT §13](AWS-DEPLOYMENT.md#13-day-to-day-operation) |
| Lost or overwritten card key (`arbor/access-card-hash-key`) | Put back the saved copy: `npm run aws -- card-key --replace-running < card-key.txt`. Without a copy, re-enroll every card and set up every reader again | [AWS-DEPLOYMENT §16](AWS-DEPLOYMENT.md#bringing-a-removed-site-back), [HARDWARE-GUIDE §7](HARDWARE-GUIDE.md#7-adding-a-reader) |
| Orange Pi or its SD card fails | Set up the Pi again and put back the private copy of its setup (controller folders, key and secret files, `arbor-*` services); without the copy, set each reader up again under a new reader ID | [HARDWARE-GUIDE §6](HARDWARE-GUIDE.md#6-orange-pi-gateway) |
| Reader stopped working | Power cycle, then the hardware troubleshooting table | [HARDWARE-GUIDE §9](HARDWARE-GUIDE.md#9-troubleshooting) |

## 6. Fixed behaviour in this version

### Payments and email

- **Card payments are off for the studio.** The server can take live payments with `STRIPE_MODE=live` ([stripe-requirements.md](stripe-requirements.md#test-and-live-mode)), but the AWS tools pass only a test key and never set `STRIPE_MODE`, so live payments on AWS need a small change to `deploy/aws`, approved live prices and a test of real charges. Payments taken at the front desk can be recorded, but a recorded payment is not proof a card was charged.
- **Sign-up needs working email.** Without email (Brevo or SendGrid) configured, new members can't confirm their accounts.

### Hosting and operations

- **Sign-in rate limits are per process and in memory.** They reset on restart and aren't shared between servers.
- **Annual validity is fixed.** Waivers and certifications expire after 365 days; changing that needs a new migration.
