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
| `docs/hosting/` | Sponsor self-hosting template: Docker Compose, Caddy, `arbor.sh` helper | [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md) |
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
| Brevo account, Stripe account, RIT device registrations | Team-owned accounts |

## 3. Setting it up

| Goal | Follow |
|---|---|
| Run it on a laptop to look around | `npm run dev` ([BACKEND-GUIDE.md §8](BACKEND-GUIDE.md#8-local-installation)). Needs Node 24 and Docker. Sample data only |
| Host it for the studio | [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md), sections 1–10. One Ubuntu 24.04 server running Docker |
| Readers and gateway | [HARDWARE-GUIDE.md](HARDWARE-GUIDE.md) |

In [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md), use `ARBOR_VERSION=handoff-01` and the commit from `VERSION.txt` as the "reviewed commit".

## 4. Moving from the RIT server to sponsor-owned hosting

The live site runs on RIT's RLES server, which the team won't control after the course ends. Moving to a sponsor-owned server means a new installation plus either a fresh start or a copy of the existing records.

### Decide first

- **Fresh start or keep records?** A fresh start is simpler (SPONSOR-HANDOFF Path A). Keeping members, payments, waivers and history needs a database transfer (Path B).
- **Which records are real?** The RLES site has held test and demo accounts during the project. Agree which accounts and records to keep before copying anything ([UNIFIED-ENVIRONMENT.md](UNIFIED-ENVIRONMENT.md)).
- **Readers:** keep using the existing Orange Pi and readers (they will need re-pointing), or leave access control off at first.

### Steps (Path B, keeping records)

1. **Build the new server** to the point of a running database (SPONSOR-HANDOFF sections 1–6). Don't initialize a new database.
2. **Agree a cutover time.** Changes made on the old site after the copy are lost, so announce a short pause.
3. **On the RLES server:** pause releases (`touch /srv/arbor-full/auto-deploy/PAUSED`), then take a fresh dump of `arbor_email_dev` from `arbor-email-db` (`pg_dump -Fc --no-owner`) and check it with `pg_restore --list`.
4. **Transfer privately:** the dump, plus the values below. Copy them over SSH, not email or chat.

   | Value | Copy it? | Why |
   |---|---|---|
   | `ACCESS_CARD_HASH_KEY` | **Yes, if keeping cards or readers** | Enrolled cards and reader secrets are encrypted or hashed with it. A new key makes every card and reader invalid |
   | JWT signing key | No | A new key only signs everyone out once |
   | Brevo key | Sponsor's own account | New sender domain and account in the sponsor's name |
   | Stripe test keys | Sponsor's own account | Test mode only in this release |
   | Database password | No | The new server generates its own |

5. **Restore** with `bash docs/hosting/arbor.sh restore-new .sponsor-backups/<file>.dump`, then `bash docs/hosting/arbor.sh migrate` if the release has newer migrations.
6. **Check the copy:** member, membership, payment and waiver counts against the old site; staff and admin sign-in; a test booking.
7. **Switch the address.** Point DNS at the new server (SPONSOR-HANDOFF section 3). If the address changes, update `APP_ORIGIN` / `PUBLIC_HOST`, the Stripe webhook URL and the Brevo webhook URL.
8. **Re-point the readers** (if used): add the gateway to `ACCESS_SETUP_GATEWAYS_JSON` on the new server, and change `backend_url` in the Orange Pi's controller and gateway configs to the new address. `install_setup.py` refuses an implicit backend change, so this is a reviewed manual edit. The Pi's own TLS certificate and the readers' firmware don't change.
9. **Keep the RLES server and its backups untouched** until the sponsor has run the new site for an agreed period.

Everything in this section is a plan. A full copy from RLES into a sponsor server has not been rehearsed; the restore step itself is tested automatically in CI against the sponsor template (`docs/hosting/verify-ci.sh`).

## 5. Recovery

| Situation | What to do | Details |
|---|---|---|
| Bad update | Go back to the previous image only if it supports the current schema; otherwise stop member writes and get the technical owner. Don't restore a backup just to undo an update | SPONSOR-HANDOFF §12 |
| Lost or damaged database | Restore the latest backup into a new empty database with `arbor.sh restore-new` | SPONSOR-HANDOFF §11 |
| Lost server | New server, same steps as Path B, from the latest **off-server** backup | SPONSOR-HANDOFF §6, §11 |
| Lost JWT key | Generate a new one; everyone signs in again | BACKEND-GUIDE §7 |
| Lost `ACCESS_CARD_HASH_KEY` | No recovery: re-enroll every card and set up every reader again | HARDWARE-GUIDE §7 |
| Reader stopped working | Power cycle, then follow the hardware troubleshooting table | HARDWARE-GUIDE §9 |

The sponsor template's backups are manual (`arbor.sh backup`) and stay on the server until someone copies them off. **Schedule daily backups and an off-server copy before going live**, and practise one restore into an empty database.

## 6. Known limitations

### Payments and email

- **Stripe is test mode only.** Live card payments need a code change and review. Payments taken at the front desk can be recorded, but a recorded payment is not proof a card was charged.
- **Sign-up needs working email.** Without Brevo configured, new members can't confirm their accounts.

### Readers and hardware

- **No door strike or machine switching.** Readers show green/red only. Nothing physical is unlocked or powered ([HARDWARE-GUIDE.md §4](HARDWARE-GUIDE.md#4-door-strike-and-relay-tested-vs-untested)).
- **The website's Add reader flow only supports the old 1.7.1 C3 firmware.** New readers on 1.9.1 are set up by hand ([HARDWARE-GUIDE.md §7](HARDWARE-GUIDE.md#7-adding-another-reader)).
- **Both readers were offline** as of November 23, 2026 ([HARDWARE-GUIDE.md §1](HARDWARE-GUIDE.md#1-system-overview)).

### Hosting and operations

- **Not yet proven on a real sponsor server:** DNS and HTTPS, off-server backups, monitoring and production load ([hosting/VALIDATION.md](hosting/VALIDATION.md)).
- **Sign-in rate limits are per process and in memory.** They reset on restart and aren't shared between servers.
- **Annual validity is fixed.** Waivers and certifications expire after 365 days; changing that needs a new migration.

### Code and documents

- **Some older documents are out of date.** The list is in [BACKEND-GUIDE.md §16](BACKEND-GUIDE.md#16-out-of-date-documents).
- **Some Orange Pi code isn't in the repository** (`reader-watch`, `/opt/arbor-console`) ([HARDWARE-GUIDE.md §10](HARDWARE-GUIDE.md#10-known-gaps)).
