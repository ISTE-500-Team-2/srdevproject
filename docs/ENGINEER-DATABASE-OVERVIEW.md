# The Collaboratory: Database Overview

**Team Arbor · Database maintainer and engineer guide**

The database is a record system that manages The Collaboratory's member site and staff workspace. This engineer's edition is for the team and focuses on database structure, integrity, maintenance, and recovery. It is separate from the plain-language Database Overview for the studio (`docs/SPONSOR-DATABASE-OVERVIEW.md`).

Checked against the handoff release (`handoff-01`) on November 30, 2026, which has 80 migration files. Recheck the selected release before launch.

## Backbone of the database

The database uses PostgreSQL 16, which connects member accounts to memberships, payments, reservations, training, waivers, and activity. The backend checks the member's records when a user books equipment or requests access. Authenticated reader requests also go through the application and use the same database connection pool.

The studio hosts ARBOR on AWS as one CloudFormation stack (`deploy/aws/arbor.yaml`, described in [AWS-DEPLOYMENT.md §1](AWS-DEPLOYMENT.md#1-what-gets-built)). PostgreSQL runs on Amazon RDS with encrypted storage, in two private subnets with no route to the internet. Its security group accepts connections only from the app server, and the application connects over TLS with full certificate verification. The application runs in Docker on one EC2 server behind an internal load balancer, and CloudFront serves the site over HTTPS. The database password, sign-in key, card key, and email and payment keys are kept in AWS Secrets Manager; the server reads them on each start and keeps them only under `/run/arbor`, in memory. Backups are RDS automated backups and snapshots, not files on the server.

The repository also has a single-server alternative that runs everything with Docker Compose (`docs/hosting/`, [SPONSOR-HANDOFF.md](SPONSOR-HANDOFF.md)). This guide describes the AWS setup.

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

**Account access.** The application checks account authentication, permissions, and record ownership. Role assignments are retrieved from the database, and permissions come from the user's roles. New passwords are stored using bcrypt hashing, and database workflows use parameterized queries. The database is not reachable from the internet, and the database engineer must protect the AWS sign-ins, the keys in Secrets Manager, and the snapshots.

**History.** Business actions produce audit entries. The database captures change metadata on covered tables and rejects ordinary updates and deletions of audit entries. However, on AWS the application connects as `arbor`, the RDS master user that created and owns the tables, so it has enough privileges to modify these protections. The audit triggers protect against ordinary writes and mistakes, not against someone with control of that account, the app server, or the AWS account. Signatures and policy versions are retained separately; a signature alone does not guarantee an earlier signing-time document can be reconstructed if no copy was stored.

**Truncation.** Almost every application table refuses `TRUNCATE`, not just audit tables. Database engineers must use `DELETE` for permitted cleanup, respecting foreign keys and audit protections. Audit entries remain protected from ordinary deletion.

**Waiver and certification validity.** Migration 038 enforces the 365-day validity period using `CHECK (validity_days = 365)`. Changing the period requires a new migration rather than just editing a configuration value.

## Operating the database

This section covers database responsibilities on the studio's AWS setup. The complete setup, backup, recovery, and update procedures are in [AWS-DEPLOYMENT.md](AWS-DEPLOYMENT.md). Commands starting with `sudo arbor` run in a Session Manager shell on the app server ([§1](AWS-DEPLOYMENT.md#1-what-gets-built) explains how to open one). Commands starting with `npm run aws --` run on an operator's computer, from the unzipped source package, with the `arbor-agent` AWS profile ([§2](AWS-DEPLOYMENT.md#give-the-agent-limited-access)). Record the AWS account and region, responsible engineer, support contact, and running release tag. Keep credentials and member data out of support messages.

### Start a new installation

The studio is starting with a fresh database. The previous RIT servers held only test and demonstration data, so there are no existing member records to transfer.

Follow [AWS-DEPLOYMENT.md §2](AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended), which sets everything up with:

```sh
npm run aws -- deploy
```

or [§5–§8](AWS-DEPLOYMENT.md#5-first-pass-network-database-and-build-pipeline) for the same steps by hand in the AWS console. The first pass creates an empty RDS database. In the second pass, with **DatabaseSetup** `new` ([§7](AWS-DEPLOYMENT.md#7-the-studio-database)), the first app server finds the database has no tables and applies the base schema and every migration, without sample member accounts. A database that already has tables is never initialized again. Before it starts the application, every new server checks that all of its release's migrations are applied; if they are not, it refuses to start and CloudFormation rolls the update back. The base schema script begins with `DROP TABLE IF EXISTS`; never run it directly against existing data.

A fresh installation includes the following starting business data:

- Monthly membership ($95) and Day pass ($25) plans.
- Eight studios, equipment, and a building.
- The terms waiver (already enabled), certifications, and class templates.
- Roles and permissions.

The studio must review all starting records, prices, terms, roles, and training requirements before launch. Equipment waivers are not supplied, and there are no rooms initially. The database engineer must add the required rooms with `sudo arbor psql` before they can be booked or used for classes ([AWS-DEPLOYMENT.md §7](AWS-DEPLOYMENT.md#7-the-studio-database)). Studio rates are pre-filled ($350, $750, $1,200). An administrator confirms the rate and sets a cancellation policy to open each studio. Adding or renaming studios requires a database change, also shown in §7.

Follow [AWS-DEPLOYMENT.md §16](AWS-DEPLOYMENT.md#16-before-launch) for launch checks. Verify the database is healthy and that the member and staff workflows use the expected records before inviting users.

### Approve the first administrator

Follow [AWS-DEPLOYMENT.md §10](AWS-DEPLOYMENT.md#10-first-administrator). The person registers and confirms their email first, then:

```sh
npm run aws -- server promote-owner <email>
```

or `sudo arbor promote-owner <email>` on the app server. It promotes only an active, confirmed account, and refuses while any active administrator exists; the promotion is recorded in the staff audit. Verify the intended account before promotion. The person signs out and back in to get staff tools. This bootstrap is only for a new database without an active administrator; later role changes belong in the application, and a restored database keeps its existing administrators.

## Recovery and updates

### Back up and rehearse recovery

Follow [AWS-DEPLOYMENT.md §12](AWS-DEPLOYMENT.md#12-backups-and-recovery).

RDS takes a daily automated backup and keeps transaction logs, so the database can be restored to any minute within the retention period (**BackupRetentionDays**, 14 days by default). Snapshots are also taken before every migration (`arbor-pre-migrate-…`), whenever someone takes one by hand (`arbor-manual-…`), and when CloudFormation replaces or deletes the database (a final snapshot). Snapshots stay until someone deletes them. To take one by hand:

```sh
npm run aws -- server backup
```

or `sudo arbor backup` on the app server. It waits until the snapshot is available, and it does not test a restore. Backups and snapshots stay in the stack's AWS account and region; if the studio's recovery plan needs copies elsewhere, copy snapshots to another region or account. Protect access to snapshots because they contain member data. No backup includes the card key in Secrets Manager, so keep a private copy of it ([AWS-DEPLOYMENT.md §16](AWS-DEPLOYMENT.md#16-before-launch), step 5), along with `.local/aws/settings.json` and the source package of each release.

Agree retention and acceptable data-loss and recovery-time targets with the studio, and practice restores. Keep the source package for each release whose backups are retained, and record the running release (`npm run aws -- status`) with each manual snapshot: a snapshot taken before a release that changed the database must be restored with the release that was running when it was taken.

A restore builds a new RDS database from a snapshot, switches the app server to it, then snapshots and deletes the old database; writes made after the snapshot will not be present. For a point in time, first restore to a temporary instance in the RDS console and snapshot it. The restore itself is two stack updates by a person with administrator access: **DeletionProtection** `false` on its own, then **RestoreFromSnapshot** with **EmailEnabled** `false` ([AWS-DEPLOYMENT.md §12, Restore the database](AWS-DEPLOYMENT.md#restore-the-database)). Rehearse on the test stack before launch ([§16](AWS-DEPLOYMENT.md#16-before-launch)), with test addresses the studio controls. Never rehearse by restoring over the only working database.

Leave **RestoreFromSnapshot** set afterwards: clearing it replaces the restored database with an empty one. Before turning email back on, review the emails that were waiting in the snapshot ([Emails waiting to go out](AWS-DEPLOYMENT.md#emails-waiting-to-go-out)).

Check member records, memberships, recent transactions, permissions, waivers and signed-copy retrieval, and migration history. Record the snapshot, release, latest recovered transaction, engineer, date, and outcome.

### Apply a reviewed update

Follow [AWS-DEPLOYMENT.md §11](AWS-DEPLOYMENT.md#11-releasing-updates). Before an update, confirm a restore has been rehearsed and note the running release (`npm run aws -- status`). Then put the reviewed source package where the previous one was and run:

```sh
npm run aws -- deploy
```

`deploy` builds the release and checks whether it has migrations the database lacks. If it does, it runs `sudo arbor migrate <tag>` on the app server, which takes an RDS snapshot, waits for it, applies the migrations with the new release, and runs the read-only migration check. Only then does the stack update start a new server, which runs the same check before starting and replaces the old server once it passes. By hand, run `sudo arbor migrate <tag>` before updating the stack's **ImageTag**. `npm run aws -- rollback <tag>` goes back to an earlier release and leaves migrations in place, so an older release is only safe to go back to if it supports the current schema; restoring a snapshot instead loses writes made after it. Do not edit an already applied migration. Never clear **RestoreFromSnapshot**, turn off **DeletionProtection** outside the restore and removal steps, or run demo seed or legacy create scripts as troubleshooting. Verify the migration result, application health, and representative database workflows after the update.

The migration runner applies pending numbered SQL files in filename order, checks stored SHA-256 checksums, and commits those changes and their history together. Migration numbers are not unique: 14 numbers are used more than once, including four files beginning with `010_`. It then completes online changes outside that transaction while holding the same advisory lock. If the online phase fails, the numbered changes remain committed; a retry checks the history and attempts online work again. Migration-history rows alone do not prove the entire update finished; the read-only check (`backend/src/scripts/verify-migrations.ts`) covers both phases, and on AWS it runs after every `sudo arbor migrate` and before every new app server starts.

For routine care, follow [AWS-DEPLOYMENT.md §13](AWS-DEPLOYMENT.md#13-day-to-day-operation): check backups, restore rehearsals, the alarms sent to **AlertEmail** (one fires when the database has under 2 GB free; RDS grows its storage on its own up to 200 GB), email delivery, and service health (`npm run aws -- status` and `npm run aws -- server logs 200`), and run the monthly patch update. Redact member information before sharing logs.

## Acceptance and code reference

Before operational acceptance, identify the responsible engineers; approve membership terms, prices, roles, policies, and training requirements; demonstrate recovery; and verify representative reports and member and staff workflows. Staff-recorded payments document external transactions; the studio's AWS site leaves Stripe off ([AWS-DEPLOYMENT.md §9](AWS-DEPLOYMENT.md#stripe-for-a-developer-adding-card-payments-later)). Test physical reader behavior separately at the site.

### Dated verification evidence

- September 8, 2026: Software verification covered membership transactions, duplicate requests, stale edits, conflicting reservations, waiver versions, repeated migration runs, and data persistence after restart.
- October 16, 2026: A local archive-restore check recovered migration history and audit records. There were 19 migrations at that time; the handoff release has 80.
- November 11, 2026: A local load test on `testingBranch` used 500 synthetic members and 45,414 requests, mostly card-reader access decisions. The handoff reports no errors or incorrect access decisions and 390 passing backend integration tests. These results are evidence for that test environment, not for the studio's server or physical readers.
- November 28, 2026: The full AWS setup ran in a real AWS account: a new database, a release update, a snapshot restore, a rollback, and removing everything ([AWS-DEPLOYMENT.md §16](AWS-DEPLOYMENT.md#16-before-launch)).

No live studio database was inspected for this guide. Recheck the selected release and installation before launch, and agree on recovery targets with the studio.

### Where maintainers can look

| Location | Purpose |
| --- | --- |
| `ddl/collaboratory-db-create.sql` | Base schema; destructive statements make it unsuitable for direct use on an existing database. |
| `database/migrations/` | Versioned schema changes and database protections. |
| `backend/src/db.ts` | Database access and transactions. |
| `backend/src/scripts/migrate.ts` and `online-migrations.ts` | Migration history, locking, and online migration work. |
| `docs/rbac.md` and `backend/src/passwords.ts` | Permissions and password hashing. |
| `docs/AWS-DEPLOYMENT.md` | Setup (§2, §5–§8), studio database (§7), first administrator (§10), updates (§11), backups and recovery (§12), routine care (§13), and launch checks (§16). |
| `deploy/aws/arbor.yaml` | CloudFormation stack, including the RDS database, its backups, and Secrets Manager. |
| `deploy/aws/host/arbor` | Server tool (`sudo arbor`): database setup on a new server, `migrate`, `backup`, `promote-owner`, and `psql`. |
| `deploy/aws/arbor-aws.mjs` | Operator tool (`npm run aws --`): `deploy`, `rollback`, and `server` commands. |
| `docs/hosting/first-admin.sql` | First-administrator script run by `arbor promote-owner`. |
| `docs/SPONSOR-HANDOFF.md` and `docs/hosting/` | Single-server alternative with Docker Compose and its `arbor.sh` helper. |
| `docs/PRIMARY-VERIFICATION.md`, `docs/hosting/VALIDATION.md`, and `docs/reviews/load-testing-2026-11-11/` | Dated project verification and test evidence. |

## Maintaining this guide

Its source is `docs/ENGINEER-DATABASE-OVERVIEW.md`, printed as `docs/print/ARBOR-Engineer-Database-Overview.pdf` and `.docx`. The plain-language overview for the studio is `docs/SPONSOR-DATABASE-OVERVIEW.md`, printed as `docs/print/ARBOR-Database-Overview.pdf` and `.docx`. Keep the two guides separate. After editing either source, rebuild the printed copies with `bash docs/print/build-database-overviews.sh`.

Update the engineer guide when the schema, database responsibilities, release limits, or verification evidence changes. Keep dated project checks distinct from acceptance of the studio's actual installation.
