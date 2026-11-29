# ARBOR Source Handoff

**For:** Steph and The Collaboratory's technical contact  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Package:** `arbor-source-handoff-01-<commit>.zip`. `VERSION.txt` inside it gives the exact commit and build date.

This package is the complete ARBOR source as of the commit in `VERSION.txt`: website, backend, database migrations, deployment tooling, reader firmware and Orange Pi gateway code. It contains no passwords, keys, member data or backups.

## 1. Check the package

```sh
sha256sum -c arbor-source-handoff-01-<commit>.zip.sha256
unzip arbor-source-handoff-01-<commit>.zip
cat arbor-source-handoff-01-<commit>/VERSION.txt
```

The same commit is on GitHub at https://github.com/ISTE-500-Team-2/srdevproject. To rebuild the package from any commit: `scripts/package-source.sh <label> <commit>`.

## 2. What's inside

| Folder | Contents | Guide |
|---|---|---|
| `backend/` | Node/Express API, background jobs, tests | [BACKEND-GUIDE.md](BACKEND-GUIDE.md) |
| `frontend/` | React website, tests | [frontend/README.md](../frontend/README.md) |
| `database/migrations/` | 79 versioned schema changes | [SPONSOR-DATABASE-OVERVIEW.md](SPONSOR-DATABASE-OVERVIEW.md) |
| `ddl/` | Original base schema and sample data (destructive; new databases only) | [BACKEND-GUIDE.md §10](BACKEND-GUIDE.md#10-postgresql) |
| `deploy/aws/` | AWS CloudFormation stack and server tool | [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md) |
| `docs/hosting/` | Single-server alternative: Docker Compose, Caddy, `arbor.sh` helper | [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md) |
| `deploy/` | RIT server release tooling; `deploy/reader/` is the Orange Pi gateway code | [BACKEND-GUIDE.md §13](BACKEND-GUIDE.md#13-production-deployment-rles-server) |
| `firmware/arbor_reader/` | Reader firmware 1.9.1 with prebuilt images in `dist/1.9.1/` | [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md) |
| `hardware/orange-pi-image/` | Earlier Orange Pi image build and kiosk (not what the current Pi runs) | [HARDWARE-GUIDE.md §6](HARDWARE-GUIDE.md#6-orange-pi-gateway) |
| `docs/` | All documentation, acceptance records, printable guides in `docs/print/` | — |
| `.github/workflows/` | Automated tests that run on every change | [BACKEND-GUIDE.md §9](BACKEND-GUIDE.md#9-testing-and-ci) |

### Not in the package

These are held separately and must be handed over privately, never by email or chat:

| Item | Where it is now |
|---|---|
| Database contents (members, payments, waivers, check-ins) | `arbor_email_dev` on the RIT RLES server, with daily backups there |
| JWT signing key, database passwords, Brevo key, Stripe test keys, webhook tokens | `/srv/arbor-full/` on the RLES server |
| `ACCESS_CARD_HASH_KEY` (card and reader identities depend on it) | RLES app env file |
| Reader link keys, backend secrets, gateway key, gateway TLS key | Orange Pi, `/home/orangepi/` |
| Full-flash backups of the readers (include Wi-Fi password and link key) | Max's MacBook |
| 3D-printed case models | Max's MacBook |
| Brevo account (RLES email), Stripe account, RIT device registrations | Team-owned accounts |

## 3. Setting it up

| Goal | Follow |
|---|---|
| **Start here**, or hand the code to an AI coding agent | [GET-STARTED.md](GET-STARTED.md) |
| Run it on a laptop to look around | `npm run dev` ([BACKEND-GUIDE.md §8](BACKEND-GUIDE.md#8-local-installation)). Needs Node 24 and Docker. Sample data only |
| **Host it for the studio on AWS** | [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md): one CloudFormation stack (S3 + CloudFront, EC2 behind a load balancer, RDS). **Recommended: let an AI agent run the setup** with `npm run aws` ([§2](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended)); manual steps are included |
| Host it on one cheaper server instead | [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md) (Docker Compose on Ubuntu) |
| Readers and gateway | [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md) |

Upload this package unchanged as `source/arbor-source.zip`: the AWS build reads `VERSION.txt` to name the release.

## 4. Moving from the RIT server to AWS

The live site runs on RIT's RLES server, which the team won't control after the course ends. [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md) covers the move step by step; with an agent, `npm run aws -- deploy` runs steps 2–4 and stops for the parts that need a person (the dump, the card key, DNS, keys). In short:

1. **Decide:** a fresh start (`DatabaseSetup=new`), or keep members, payments, waivers and history (`restore`). The RLES site has held test and demo accounts during the project; agree which records are real before copying ([UNIFIED-ENVIRONMENT.md](UNIFIED-ENVIRONMENT.md)).
2. **First pass** of the stack (network, database, build pipeline), then **build** the release from this package.
3. **To keep records:** pause RLES releases, dump `arbor_email_dev`, upload it to the stack's `transfer/` folder, and copy `ACCESS_CARD_HASH_KEY` into the stack's card-key secret. Anything changed on RLES after the dump is not moved.
4. **Second pass** with the release tag: servers, load balancer, CloudFront. The server loads the dump into the empty database, applies migrations, and only then starts.
5. **Connect** email (Brevo or SendGrid), Stripe (new webhook URLs) and the Orange Pi (`backend_url`), and point the domain at CloudFront.
6. **Keep the RLES server and its backups untouched** until the studio has run the AWS site for an agreed period.

What carries over and what doesn't:

| Value | Copied? | Why |
|---|---|---|
| Database records | Yes (restore) | Members keep their accounts and passwords |
| `ACCESS_CARD_HASH_KEY` | **Yes, if keeping cards or readers** | Enrolled cards and reader secrets depend on it |
| JWT signing key | No | A new one is generated; everyone signs in again once |
| Brevo or SendGrid key | No | AWS uses the studio's own email account (Brevo's free plan is enough) |
| Stripe test keys | Studio's own account | Test mode only in this release |
| Database password | No | Generated by the stack |

## 5. Recovery

| Situation | What to do | Details |
|---|---|---|
| Bad release | `npm run aws -- rollback <previous tag>`, or update the stack with the previous `ImageTag`; leave the database alone | [AWS-DEPLOYMENT §11](AWS-DEPLOYMENT.md#11-releasing-updates) |
| Lost or damaged data | Rebuild the database from a snapshot or a point in time with `RestoreFromSnapshot` | [AWS-DEPLOYMENT §12](AWS-DEPLOYMENT.md#12-backups-and-recovery) |
| App server fails | Replaced automatically by its Auto Scaling group | [AWS-DEPLOYMENT §1](AWS-DEPLOYMENT.md#1-what-gets-built) |
| Lost JWT key | In **Secrets Manager → arbor/jwt-signing-key**, set a new random value of 64+ characters, then `npm run aws -- server restart`; everyone signs in again | [AWS-DEPLOYMENT §13](AWS-DEPLOYMENT.md#13-day-to-day-operation) |
| Lost `ACCESS_CARD_HASH_KEY` | No recovery: re-enroll every card and set up every reader again | HARDWARE-GUIDE §7 |
| Reader stopped working | Power cycle, then the hardware troubleshooting table | HARDWARE-GUIDE §9 |

## 6. Known limitations

### Payments and email

- **Stripe is test mode only.** Live card payments need a code change and review. Payments taken at the front desk can be recorded, but a recorded payment is not proof a card was charged.
- **Sign-up needs working email.** Without email (Brevo or SendGrid) configured, new members can't confirm their accounts.

### Readers and hardware

- **No door strike or machine switching.** Readers show green/red only. Nothing physical is unlocked or powered ([HARDWARE-GUIDE.md §4](HARDWARE-GUIDE.md#4-door-strike-and-relay-tested-vs-untested)).
- **The website's Add reader flow handles mini readers on firmware 1.9.1, but hasn't yet been run on a real reader.** Big readers are set up by hand ([HARDWARE-GUIDE.md §7](HARDWARE-GUIDE.md#7-adding-another-reader)).
- **Both readers were offline** as of November 23, 2026 ([HARDWARE-GUIDE.md §1](HARDWARE-GUIDE.md#1-system-overview)).

### Hosting and operations

- **Email, Stripe, a custom domain and alarm emails haven't been tried on AWS.** The rest of the setup was run in a real AWS account on November 28, 2026 ([BACKEND-GUIDE.md §14](BACKEND-GUIDE.md#how-the-aws-setup-was-tested)). Do one end-to-end run with real email before launch.
- **Sign-in rate limits are per process and in memory.** They reset on restart and aren't shared between servers.
- **Annual validity is fixed.** Waivers and certifications expire after 365 days; changing that needs a new migration.

### Code and documents

- **Some Orange Pi code isn't in the repository** (`reader-watch`, `/opt/arbor-console`) ([HARDWARE-GUIDE.md §10](HARDWARE-GUIDE.md#10-known-gaps)).
