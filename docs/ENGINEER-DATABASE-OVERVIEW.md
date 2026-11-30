# The Collaboratory: Database Overview

**Team Arbor · Database maintainer and engineer guide**

The database is a record system that manages The Collaboratory's member site and staff workspace. This engineer's edition is for the team and focuses on database structure, integrity, maintenance, and recovery. It is separate from the plain-language Database Overview for Steph.

Source references: `main` at `e03fce49` (original engineer review); AWS handoff `handoff-01-6ac8ba61` (For the team).

Revised November 29, 2026. AWS commands and the selected release must be checked against the deployment guide before launch.

## Backbone of the database

The database uses PostgreSQL 16, which connects member accounts to memberships, payments, reservations, training, waivers, and activity. The backend checks the member's records when a user books equipment or requests access. Authenticated reader requests also go through the application and use the same database connection pool.

The studio's hosting configuration uses Amazon RDS for PostgreSQL on AWS. The database is on a private network and is not directly accessible from the internet. Its storage is encrypted, and the application uses an encrypted database connection that verifies the server. The web application uses HTTPS to secure communication between users and the application. Database credentials are stored in AWS Secrets Manager, and automated backups are maintained separately from the running database.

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

**Account access.** The application checks account authentication, permissions, and record ownership. Role assignments are retrieved from the database, and permissions come from the user's roles. New passwords are stored using bcrypt hashing, and database workflows use parameterized queries. The AWS database is not publicly accessible, and the database engineer must protect the configuration, secrets, and backups.

**History.** Business actions produce audit entries. The database captures change metadata on covered tables and rejects ordinary updates and deletions of audit entries. However, the application connects as the database owner on AWS, so its database account has enough privileges to modify these protections. The audit triggers protect against ordinary writes and mistakes, not against someone with control of that account or the server. Signatures and policy versions are retained separately; a signature alone does not guarantee an earlier signing-time document can be reconstructed if no copy was stored.

**Truncation.** Almost every application table refuses `TRUNCATE`, not just audit tables. Database engineers must use `DELETE` for permitted cleanup, respecting foreign keys and audit protections. Audit entries remain protected from ordinary deletion.

**Waiver and certification validity.** Migration 038 enforces the 365-day validity period using `CHECK (validity_days = 365)`. Changing the period requires a new migration rather than just editing a configuration value.

## Operating the database

This guide covers database responsibilities for the studio's AWS installation. For the complete AWS setup, deployment, backup, recovery, and update procedures, use `docs/AWS-DEPLOYMENT.md` in the reviewed handoff. Record the environment, account, region, responsible engineer, support contact, and release commit. Keep credentials and member data out of support messages.

### Start a new installation

The studio is starting with a fresh database. The previous RIT servers held only test and demonstration data, so there are no existing member records to transfer.

Follow AWS-DEPLOYMENT §7 for installation. The base schema and migrations establish the database without sample member accounts. The legacy schema script contains destructive statements; do not run it directly against existing data.

A fresh installation includes the following starting business data:

- Monthly membership ($95) and Day pass ($25) plans.
- Eight studios, equipment, and a building.
- The terms waiver (already enabled), certifications, and class templates.
- Roles and permissions.

The studio must review all starting records, prices, terms, roles, and training requirements before launch. Equipment waivers are not supplied, and there are no rooms initially. The database engineer must add the required rooms before they can be booked or used for classes. Studio rates are pre-filled ($350, $750, $1,200). An administrator confirms the rate and sets a cancellation policy to open each studio. Adding or renaming studios requires a database change.

Follow AWS-DEPLOYMENT §16 for launch checks. Verify the database is healthy and that the member and staff workflows use the expected records before inviting users.

### Approve the first administrator

Follow AWS-DEPLOYMENT §10 for first-administrator setup. The AWS command referenced there is:

```sh
npm run aws -- server promote-owner <email>
```

No typed approval phrase is required. Verify the intended account before promotion. This bootstrap is only for a new database without an active administrator; later role changes belong in the application.

## Recovery and updates

### Back up and rehearse recovery

For backup and restoration procedures, follow the AWS deployment guide, including AWS-DEPLOYMENT §12 for recovery. Amazon RDS maintains daily backups and supports point-in-time recovery within the available 14-day retention window. The deployment workflow also takes snapshots before database changes.

Manual snapshots and snapshots taken before database replacement or removal remain until deleted. By default, backups stay in the same AWS account and region. Protect access to them because they contain member data. Decide whether additional copies in a separate AWS account or region are needed.

Assign a database engineer to monitor backups, agree on retention and acceptable data-loss and recovery-time targets, and practice restores. Keep the source package for each release whose backups are retained, and record the matching release with each manual snapshot.

A restore creates a new database; writes made after the selected recovery point will not be present. Rehearse using a compatible release in an isolated environment with email and hardware integrations disabled. Never rehearse by overwriting the only working database.

Check member records, memberships, recent transactions, permissions, waivers and signed-copy retrieval, and migration history. Record the snapshot or recovery point, release, latest recovered transaction, engineer, date, and outcome.

### Apply a reviewed update

Follow AWS-DEPLOYMENT §11 for the reviewed update and release rollback procedures. AWS updates do not take the site down; if an update fails, it rolls back automatically and the old server keeps running. To undo a release, use the rollback workflow in §11 rather than restoring a database backup.

The release rollback command referenced in §11 is:

```sh
npm run aws -- rollback <tag>
```

Before an update, review database compatibility and confirm a known-good restore exists. An older release must support the current schema. Do not edit an already applied migration. Verify the migration result, application health, and representative database workflows after the update.

The migration runner applies pending numbered SQL files in filename order, checks stored SHA-256 checksums, and commits those changes and their history together. Migration numbers are not unique: 14 numbers are used more than once, including four files beginning with `010_`. It then completes online changes outside that transaction while holding the same advisory lock. If the online phase fails, the numbered changes remain committed; a retry checks the history and attempts online work again. Migration-history rows alone do not prove the entire update finished.

For routine care, check backup status, restore rehearsals, RDS storage capacity, HTTPS, email delivery, and service health. Redact member information before sharing logs.

## Acceptance and code reference

Before operational acceptance, identify the responsible engineers; approve membership terms, prices, roles, policies, and training requirements; demonstrate recovery; and verify representative reports and member and staff workflows. Staff-recorded payments document external transactions; Stripe is restricted to test mode in this release. Test physical reader behavior separately at the site.

### Dated verification evidence

- September 8, 2026: Software verification covered membership transactions, duplicate requests, stale edits, conflicting reservations, waiver versions, repeated migration runs, and data persistence after restart.
- October 16, 2026: A local archive-restore check recovered migration history and audit records. There were 19 migrations at that time; the November 29 handoff records 79.
- November 11, 2026: A local load test on `testingBranch` used 500 synthetic members and 45,414 requests, mostly card-reader access decisions. The handoff reports no errors or incorrect access decisions and 390 passing backend integration tests. These results are evidence for that test environment, not for AWS or physical readers.
- November 28, 2026: The AWS handoff reports a test deployment in a real AWS account, including creation of a new database, a snapshot and restore, and verification that earlier records were intact and later records were absent. The test resources were then removed.

No live studio database was inspected for this guide. Recheck the selected release and installation before launch. The AWS handoff reports a snapshot restore taking about 20 minutes in testing; point-in-time recovery was not tested. Agree on recovery targets with the studio rather than treating the test duration as a guarantee.

### Where maintainers can look

| Location | Purpose |
| --- | --- |
| `ddl/collaboratory-db-create.sql` | Base schema; destructive statements make it unsuitable for direct use on an existing database. |
| `database/migrations/` | Versioned schema changes and database protections. |
| `backend/src/db.ts` | Database access and transactions. |
| `backend/src/scripts/migrate.ts` and `online-migrations.ts` | Migration history, locking, and online migration work. |
| `docs/rbac.md` and `backend/src/passwords.ts` | Permissions and password hashing. |
| `docs/AWS-DEPLOYMENT.md` | AWS setup (§7), first administrator (§10), updates (§11), recovery (§12), and launch checks (§16). |
| `deploy/aws/arbor.yaml` and `deploy/aws/host/arbor` | AWS infrastructure and deployment workflow. |
| `docs/PRIMARY-VERIFICATION.md`, `docs/hosting/VALIDATION.md`, and `docs/reviews/load-testing-2026-11-11/` | Dated project verification and test evidence. |

## Appendix: Single-server alternative (not the studio's setup)

ARBOR can also run on a single server using Docker Compose. This alternative is not the studio's AWS installation and should not be used to operate its RDS database.

In the single-server setup, PostgreSQL uses a private Docker network and a persistent Docker volume. The volume retains data when containers are replaced but does not replace a backup. Secrets are stored in `.sponsor-secrets/`, and manual database archives are stored in `.sponsor-backups/`. The helper and complete instructions are in `docs/hosting/arbor.sh`, `docs/hosting/compose.yml`, and `docs/SPONSOR-HANDOFF.md`.

The single-server helper uses typed confirmations for initializing an empty database (`CREATE NEW DATABASE`), restoring an archive into an empty database (`RESTORE NEW DATABASE`), applying reviewed migrations (`APPLY REVIEWED MIGRATIONS`), and promoting the first administrator (`APPROVE FIRST ADMIN`). Follow the matching release's single-server guide for the full procedures. Do not use these commands or storage paths for AWS.

## Maintaining this guide

Maintain this separate engineer's edition for the team. Its source is `docs/ENGINEER-DATABASE-OVERVIEW.md`. The sponsor overview source is `docs/SPONSOR-DATABASE-OVERVIEW.md`; keep the two guides separate.

The plain-language overview includes the PR #158 revision and its diagram, with co-author credit recorded in the commit. Keep that version separate from this engineer guide and from `docs/AWS-DEPLOYMENT.md`, which is the AWS setup and operations guide.

Update the engineer guide when the schema, database responsibilities, release limits, or verification evidence changes. Keep dated project checks distinct from acceptance of the studio's actual installation.
