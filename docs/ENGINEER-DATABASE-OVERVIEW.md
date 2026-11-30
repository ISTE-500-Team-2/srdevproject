# The Collaboratory: Database Overview

**Team Arbor · Database maintainer and engineer guide**

The database is a record system that manages The Collaboratory's member site and staff workspace. This engineer's edition is for the team and focuses on database structure, integrity, maintenance, and recovery. It is separate from the plain-language Database Overview for the studio (`docs/SPONSOR-DATABASE-OVERVIEW.md`).

Checked against `main` on November 30, 2026, which has 79 migration files. Recheck the selected release before launch.

## Backbone of the database

The database uses PostgreSQL 16, which connects member accounts to memberships, payments, reservations, training, waivers, and activity. The backend checks the member's records when a user books equipment or requests access. Authenticated reader requests also go through the application and use the same database connection pool.

The hosting template in this repository (`docs/hosting/compose.yml`) runs everything on one server with Docker Compose. PostgreSQL runs on a private container network and stores its data in a persistent Docker volume; its port is not published to the internet. Caddy serves the site over HTTPS and forwards requests to the application. Private settings and keys are kept in `.sponsor-secrets/` on the server, and manual database archives are written to `.sponsor-backups/`.

The studio plans to host on AWS. The AWS setup is not in this repository yet, so this guide describes the template above. Update the hosting, operating, and recovery sections when the AWS setup is added.

## What staff can do with these records

- Access a member's account, membership status, bookings, payments, waiver signatures, and training classes.
- Review room availability and reservations (the database prevents overlapping pending or confirmed reservations).
- Review staff changes, reader activities, and audits using records with built-in filters in the web application.
- Maintain plans, equipment, permissions, policies, and training in the staff workspace.

## Records and relationships

The original schema establishes the core tables. Numbered migrations add later workflows and protections, so the original creation script alone is not the complete database design.

| Area | Examples of records | How they are used |
| --- | --- | --- |
| Accounts and roles | Users, roles, permissions | Identify a person and the actions their account may perform. |
| Memberships and passes | Plans, issued memberships, day passes | Record offers and the access periods issued to members. |
| Payments | Payments, billing, invoices | Record amounts, status, references, and related memberships or billing periods. |
| Spaces and reservations | Buildings, rooms, equipment, reservations, studio rentals | Connect people to resources and booking periods. |
| Waivers | Policies, signatures, signed copies | Retain policy versions, signatures, and available signing-time copies. |
| Training | Certifications, member approvals, classes, enrollments | Record requirements, renewal dates, class participation, and outcomes. |
| Visits and readers | Check-ins, facility visits, readers, access events | Support visit history, reader configuration, and access review. |
| Operations | Staff audit, notification outbox, migration history | Track business changes, queued notifications, and applied schema updates. |

One account can have many memberships, payments, reservations, signatures, and visits. A reservation links a member with equipment or a room; a signature identifies a policy version. Certification assignments link a member to training requirements. Shared definitions, including plans and certification types, are separate from individual assignments. Issued plans keep snapshots of their terms so later plan edits do not rewrite earlier purchases.

## Integrity and security

**Related records.** Foreign key constraints ensure that records which reference other records point to existing entries.

**Duplicates.** Unique constraints prevent duplicates where required, including case-insensitive email addresses and repeated assignments of roles to a user.

**Reservations.** Database constraints prevent overlapping pending or confirmed reservations for a piece of equipment or a room. A 15-minute gap is required between bookings of the same resource. Studio rentals have their own no-overlap rule. The end time must be after the start time so a booking can't end before it starts.

**Transactions and retries.** Related writes can commit together or roll back together. For example, membership issuance can save the entitlement, payment, and audit entry as one operation. Request identifiers and stored payment-provider event identifiers help prevent duplicate processing in the workflows that use them. Revision fields detect stale edits in supported workflows.

**Account access.** The application checks account authentication, permissions, and record ownership. Role assignments are retrieved from the database, and permissions come from the user's roles. New passwords are stored using bcrypt hashing, and database workflows use parameterized queries. The database is not reachable from the internet, and the database engineer must protect the server, secret files, and backups.

**History.** Business actions produce audit entries. The database captures change metadata on covered tables and rejects ordinary updates and deletions of audit entries. However, in the hosting template the application connects as `arbor`, the account the PostgreSQL container creates as its superuser, so it has enough privileges to modify these protections. The audit triggers protect against ordinary writes and mistakes, not against someone with control of that account or the server. Signatures and policy versions are retained separately; a signature alone does not guarantee an earlier signing-time document can be reconstructed if no copy was stored.

**Truncation.** Almost every application table refuses `TRUNCATE`, not just audit tables. Database engineers must use `DELETE` for permitted cleanup, respecting foreign keys and audit protections. Audit entries remain protected from ordinary deletion.

**Waiver and certification validity.** Migration 038 enforces the 365-day validity period using `CHECK (validity_days = 365)`. Changing the period requires a new migration rather than just editing a configuration value.

## Operating the database

This section covers database responsibilities for the hosting template. The complete setup, backup, recovery, and update procedures are in `docs/SPONSOR-HANDOFF.md`; run every command below from the repository root on the server. Record the server, responsible engineer, support contact, and release commit. Keep credentials and member data out of support messages.

### Start a new installation

The studio is starting with a fresh database. The previous RIT servers held only test and demonstration data, so there are no existing member records to transfer.

Follow SPONSOR-HANDOFF §6, Path A:

```sh
bash docs/hosting/arbor.sh check
bash docs/hosting/arbor.sh build
bash docs/hosting/arbor.sh start-db
bash docs/hosting/arbor.sh initialize-new
```

`initialize-new` asks you to type `CREATE NEW DATABASE` and refuses a database that already has tables. It applies the base schema and every migration without sample member accounts. The base schema script contains destructive statements; never run it directly against existing data.

A fresh installation includes the following starting business data:

- Monthly membership ($95) and Day pass ($25) plans.
- Eight studios, equipment, and a building.
- The terms waiver (already enabled), certifications, and class templates.
- Roles and permissions.

The studio must review all starting records, prices, terms, roles, and training requirements before launch. Equipment waivers are not supplied, and there are no rooms initially. The database engineer must add the required rooms before they can be booked or used for classes. Studio rates are pre-filled ($350, $750, $1,200). An administrator confirms the rate and sets a cancellation policy to open each studio. Adding or renaming studios requires a database change.

Follow SPONSOR-HANDOFF §10 for launch checks. Verify the database is healthy and that the member and staff workflows use the expected records before inviting users.

### Approve the first administrator

Follow SPONSOR-HANDOFF §8. The person registers and confirms their email first, then:

```sh
bash docs/hosting/arbor.sh promote-owner <email>
```

Type `APPROVE FIRST ADMIN` when asked. The helper only promotes an active, confirmed account. Verify the intended account before promotion. This bootstrap is only for a new database without an active administrator; later role changes belong in the application, and a restored database keeps its existing administrators.

## Recovery and updates

### Back up and rehearse recovery

Follow SPONSOR-HANDOFF §11.

```sh
bash docs/hosting/arbor.sh backup
```

This writes a custom-format `pg_dump` archive to `.sponsor-backups/` and checks that PostgreSQL can read it. It does not test a restore, and the template does not schedule backups: assign someone to run or automate them on the agreed schedule. Copy each archive to a private, encrypted, off-server location, because the Docker volume does not survive losing the server. Protect access to archives because they contain member data. Also keep private copies of the environment file, the secret files, and the release commit.

Agree retention and acceptable data-loss and recovery-time targets with the studio, and practice restores. Keep the source for each release whose backups are retained, and record the matching release with each archive.

A restore loads an archive into a new, empty database; writes made after the archive was taken will not be present. Rehearse on a separate server with an empty database and with email and hardware integrations disabled:

```sh
bash docs/hosting/arbor.sh restore-new .sponsor-backups/<archive>.dump
```

Type `RESTORE NEW DATABASE` when asked. If a restore fails, do not rerun initialization or delete volumes. Never rehearse by overwriting the only working database.

Check member records, memberships, recent transactions, permissions, waivers and signed-copy retrieval, and migration history. Record the archive, release, latest recovered transaction, engineer, date, and outcome.

### Apply a reviewed update

Follow SPONSOR-HANDOFF §12. Before an update, take a backup, copy it off-server, and confirm a known-good restore exists. Then build the reviewed release and, if it adds migrations:

```sh
bash docs/hosting/arbor.sh migrate
```

`migrate` takes a backup first and asks you to type `APPLY REVIEWED MIGRATIONS`. Then run `restart` and verify the application. An older release is only safe to go back to if it supports the current schema; restoring an archive instead loses writes made after it. Do not edit an already applied migration. Never use `docker compose down -v`, delete database volumes, or run demo seed or legacy create scripts as troubleshooting. Verify the migration result, application health, and representative database workflows after the update.

The migration runner applies pending numbered SQL files in filename order, checks stored SHA-256 checksums, and commits those changes and their history together. Migration numbers are not unique: 14 numbers are used more than once, including four files beginning with `010_`. It then completes online changes outside that transaction while holding the same advisory lock. If the online phase fails, the numbered changes remain committed; a retry checks the history and attempts online work again. Migration-history rows alone do not prove the entire update finished.

For routine care, check backups, restore rehearsals, disk space (`df -h`), HTTPS, email delivery, and service health (`arbor.sh status` and `arbor.sh logs`). Redact member information before sharing logs.

## Acceptance and code reference

Before operational acceptance, identify the responsible engineers; approve membership terms, prices, roles, policies, and training requirements; demonstrate recovery; and verify representative reports and member and staff workflows. Staff-recorded payments document external transactions; Stripe is restricted to test mode in this release. Test physical reader behavior separately at the site.

### Dated verification evidence

- September 8, 2026: Software verification covered membership transactions, duplicate requests, stale edits, conflicting reservations, waiver versions, repeated migration runs, and data persistence after restart.
- October 16, 2026: A local archive-restore check recovered migration history and audit records. There were 19 migrations at that time; `main` has 79 as of November 30.
- November 11, 2026: A local load test on `testingBranch` used 500 synthetic members and 45,414 requests, mostly card-reader access decisions. The handoff reports no errors or incorrect access decisions and 390 passing backend integration tests. These results are evidence for that test environment, not for the studio's server or physical readers.

No live studio database was inspected for this guide. Recheck the selected release and installation before launch, and agree on recovery targets with the studio.

### Where maintainers can look

| Location | Purpose |
| --- | --- |
| `ddl/collaboratory-db-create.sql` | Base schema; destructive statements make it unsuitable for direct use on an existing database. |
| `database/migrations/` | Versioned schema changes and database protections. |
| `backend/src/db.ts` | Database access and transactions. |
| `backend/src/scripts/migrate.ts` and `online-migrations.ts` | Migration history, locking, and online migration work. |
| `docs/rbac.md` and `backend/src/passwords.ts` | Permissions and password hashing. |
| `docs/SPONSOR-HANDOFF.md` | Setup (§6), first administrator (§8), launch checks (§10), backups and recovery (§11), and updates (§12). |
| `docs/hosting/compose.yml` and `docs/hosting/arbor.sh` | Hosting template and its database helper commands. |
| `docs/PRIMARY-VERIFICATION.md`, `docs/hosting/VALIDATION.md`, and `docs/reviews/load-testing-2026-11-11/` | Dated project verification and test evidence. |

## Maintaining this guide

Its source is `docs/ENGINEER-DATABASE-OVERVIEW.md`, printed as `docs/print/ARBOR-Engineer-Database-Overview.pdf` and `.docx`. The plain-language overview for the studio is `docs/SPONSOR-DATABASE-OVERVIEW.md`, printed as `docs/print/ARBOR-Database-Overview.pdf` and `.docx`. Keep the two guides separate. After editing either source, rebuild the printed copies with `bash docs/print/build-database-overviews.sh`.

Update the engineer guide when the schema, database responsibilities, release limits, or verification evidence changes. Keep dated project checks distinct from acceptance of the studio's actual installation.
