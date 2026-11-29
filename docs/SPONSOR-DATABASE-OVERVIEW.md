# ARBOR Database Overview

**Prepared for:** The Collaboratory  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Date:** November 28, 2026

## 1. Purpose and business value

ARBOR's database provides the shared record system behind The Collaboratory's member website and staff workspace. It connects member accounts, memberships, payments, reservations, training, signed waivers, and access activity so staff can manage daily operations using related information in one application.

For example, a member's equipment reservation is connected to their account and the selected machine. The application checks the member's applicable membership or pass, required waiver, training, account restrictions, and reservation conditions before allowing the relevant booking or access action. These decisions use database records rather than relying on information entered in the browser alone.

### What the database contributes

- **Consistent member records:** Staff can connect a person's membership, booking, payment, and compliance history through a common account.
- **Safer scheduling:** Database rules prevent overlapping active reservations for the same equipment or room, including requests submitted at the same time.
- **Traceable decisions:** Staff changes and access activity create records that support follow-up, reporting, and review.
- **Continuity:** Documented backup and recovery procedures are provided; the sponsor must set them up and verify them.

### How it fits into ARBOR

**Member or staff browser → ARBOR application → PostgreSQL database**

Authenticated reader requests also reach the application, which evaluates the relevant database records and records access activity. Within one configured application environment, website and reader routes use the same database connection pool. Physical reader operation requires separate site acceptance.

The project uses **PostgreSQL 16**, a relational database that stores linked records in tables. The backend manages database access, permissions, and business rules. Browsers communicate with the application through HTTPS.

The studio's planned hosting is **AWS**. There the database is Amazon RDS PostgreSQL 16 with encrypted storage, in two private subnets with no internet route, reachable only from the app server over verified TLS. The single-server hosting template remains as a cheaper alternative; it keeps the database on a private container network and stores its data in a persistent Docker volume. [1, 2, 11]

<!-- pagebreak -->

## 2. Information stored and how it connects

The original schema defines the core business records. Versioned migrations extend that foundation for the application's later workflows. Reviewing the original creation script alone does not describe the complete current design. [3, 4]

| Information area | Representative tables | Purpose for The Collaboratory |
| --- | --- | --- |
| Member accounts and permissions | `user`, `role`, `user_role`, `permission`, `role_permission` | Connect identity and account status with the actions a person may perform. |
| Memberships and day passes | `membership_tiers`, `user_membership`, `day_pass` | Define offers and record the access periods issued to each member. |
| Payments and billing | `payment`, `app_membership_billing`, `app_membership_invoice` | Retain amounts, statuses, staff or provider references, and links to memberships or billing periods. |
| Facilities and scheduling | `building`, `room`, `equipment`, `reservation`, `app_studio_rental` | Identify resources and connect members to equipment, room, and studio bookings. |
| Waivers and signed copies | `waiver`, `user_waiver`, `app_signed_waiver_copy` | Preserve policy versions, signature records, and available signed-document copies. |
| Certifications and training | `certifications`, `user_certifications`, `app_training_class`, `app_training_enrollment` | Record requirements, approvals, renewal dates, scheduled classes, and enrollment outcomes. |
| Visits and reader activity | `check_in`, `app_facility_visit`, `app_access_reader`, `app_device_access_event` | Support check-in history, reader configuration, and access-decision review. |
| Accountability and communications | `app_staff_audit`, `app_notification_outbox`, `app_migration` | Track changes, queued notifications, and the schema updates applied to an installation. |

`app_migration` is not defined in the creation script or a migration file; the migration runner creates it. [5]

### Main relationships

![One account links to many memberships, payments, reservations, and waiver signatures.](assets/database-account-map.svg)

This simplified map shows one account with zero or more related records. Payments can also reference a membership, reservations connect to equipment or rooms, and waiver signatures identify a policy version. Members also have check-in history and certification assignments; classes and enrollments support their training workflow.

Shared definitions, such as membership plans and certification types, are separate from individual assignments to reduce repeated data and support consistent updates. Issued plans retain snapshots so later pricing changes do not rewrite earlier terms. Selected snapshots and document payloads use PostgreSQL's JSONB format alongside the relational tables. [3, 4]

<!-- pagebreak -->

## 3. Reliability, security, and accountability

### Preventing inconsistent records

**Linked-record checks.** Primary keys identify records, and foreign keys connect them to valid related records. Unique constraints prevent duplicates where required, including case-insensitive account email addresses and repeated assignments of the same role to the same user.

**Reservation protection.** PostgreSQL exclusion constraints reject overlapping pending or confirmed reservations for the same equipment or room. Valid-time checks reject an end time that is not after the start time. These protections apply at the database level, including when two booking requests arrive together.

**Complete transactions.** Related writes commit together or roll back on failure. For example, membership issuance can save its entitlement, payment record, and audit information as one operation, avoiding a partially completed result.

**Protection against retries and conflicting edits.** Request identifiers and stored payment-provider event identifiers help prevent duplicate processing. Revision fields let the application detect an outdated staff edit instead of silently overwriting a newer change. These controls apply to the workflows that implement them. [4, 5]

### Protecting access and sensitive information

The application checks authenticated identity, permissions, and record ownership. Members receive access to their own permitted records; staff functions require the applicable privileges. Authorization reloads role assignments from the database, so a role change does not depend solely on older sign-in claims. New account passwords are stored as bcrypt hashes. Queries use bound parameters in the reviewed database workflows. [5, 6]

On AWS, the database is not publicly accessible: its security group admits connections only from the app server, and the app verifies the database's TLS certificate. Database and application secrets are kept in AWS Secrets Manager, and storage, snapshots, and secrets are encrypted. The single-server template does not publish the database port to the internet and supplies secrets through protected configuration files. Backups contain sensitive member information and require restricted storage and access. Hosting configuration, backup encryption, and operating procedures must be verified on the sponsor's installation. [2, 11]

### Preserving a useful history

Application audit entries record business actions, and database triggers capture change metadata on covered tables without copying credentials or full row payloads into those automatic entries. Audit-table triggers reject ordinary updates, deletions, and truncation. These controls support accountability; they do not prevent a privileged database operator from changing the database's protections. The application itself connects with such an account. In the single-server template it is `arbor`, the database owner and superuser. On AWS it is the RDS master user, which holds RDS's administrative role and owns the tables; it is not a full PostgreSQL superuser, but as owner it can disable or drop the triggers. In both setups these protections stop normal application writes but are not a privilege boundary for the application's own account. [2, 11]

Waiver versions and member signatures are retained separately. A dedicated signed-copy table preserves available signing-time document payloads independently of notification cleanup. Earlier signatures without a stored copy require individual review; the existence of a signature row does not establish that its original document can be reconstructed. [4]

<!-- pagebreak -->

## 4. Installation, maintenance, and data preservation

### Controlled schema changes

Schema changes are delivered through versioned SQL migration files; the repository has 79. The migration runner applies every unapplied file in alphabetical order of the full filename (some numbers are shared, such as four `010_` files and three `044_` files), together in one transaction under a database lock. It records a SHA-256 checksum for each file and rejects changes to an already applied migration. A follow-up step then builds some indexes, checks some new constraints against existing rows, and runs two batched data updates outside that transaction, so the site is not blocked. This provides a repeatable record of an installation's schema history. [5]

If that follow-up step fails, the applied SQL changes and their history stay in place. Running the migration again checks the stored checksums and retries the follow-up work, even when no SQL files are pending. So after an update, check the command's result and the site's health: history entries alone don't prove the follow-up step finished. [5]

On AWS, `arbor migrate` takes an RDS snapshot and waits for it before applying a release's migrations, and a new app server refuses to start if its release has migrations that are not yet applied. [11]

The legacy creation scripts include destructive statements, and the insert script loads synthetic data. Existing installations must follow the documented migration or recovery path. A new installation has no sample member accounts. Migrations load starting catalog and policy data (plans and prices, studios, equipment, terms waiver, certifications, classes, roles and permissions), which the sponsor must review before launch. [1, 2, 3, 4]

### Backups and recovery

On AWS, RDS takes automatic daily backups with point-in-time recovery, kept 14 days by default (the stack's BackupRetentionDays setting). A snapshot is also taken before every migration, on demand with `arbor backup`, and when the database is replaced or the stack deleted; these are kept until deleted. A restore goes through the stack's RestoreFromSnapshot setting, which snapshots the current database and builds a replacement from the chosen snapshot; anything written after that snapshot is lost. Snapshots stay in the same AWS region and account unless the operator copies them elsewhere. [11]

In the single-server template, backups are manual (`arbor.sh backup`, which creates a PostgreSQL custom-format archive and checks that PostgreSQL can read its index); `arbor.sh migrate` also takes one first. A persistent database volume protects records across ordinary container replacement, but it does not replace a backup. That handoff procedure calls for private off-server backup copies, protected configuration and secret-file recovery copies, and a restore rehearsal into a separate empty installation. [2]

The team's server at RIT has a separate daily backup that keeps 14 copies on the same server. It is not an off-site copy or a restore test.

After any restoration, the operator should verify linked member records, memberships, payment history, signatures and signed-copy retrieval, permissions, and migration history. Monitoring, off-site copies, and recovery targets must be assigned and verified before routine operation. The sponsor should agree how much recent data may be lost and how quickly service must be restored; this document does not claim those targets have been established. [2, 11]

### Keeping environments separate

Local demos, shared school deployments, and the eventual sponsor installation are separate environments. The October 22 environment inventory identified different datasets behind the public website, NFC demo, and legacy SQL connection. Database names alone do not establish which records are authoritative.

Before any transfer, the team must identify the intended source, inventory records and configuration, rehearse recovery, and review identity and resource mappings. Accounts, access-card identities, payment references, waiver versions, and audit provenance need particular attention. The repository's cutover proposal does not automatically combine datasets or establish that a cutover occurred. The AWS guide describes moving the existing records from the team's server at RIT into a new RDS database from a single export; changes made there after the export are not moved. [7, 11]

### Ongoing responsibilities

The sponsor should designate a technical operator to maintain backups, review database and application health, monitor storage growth, apply reviewed updates, and document recovery rehearsals. Authorized studio staff should maintain plans, permissions, training approvals, equipment availability, and policies through the application's supported workflows. [2]

<!-- pagebreak -->

## 5. Verification and sponsor handoff decisions

### What the project evidence establishes

Recorded September 8 verification covers transactional issuance, duplicate-request handling, stale-edit rejection, concurrent booking protection, policy-version history, migration reruns, and preservation of records after restart. Recorded October 16 hosting checks, which applied the 19 migrations that existed then (there are now 79), include a local archive restore into a separate database with migration history and bootstrap audit preserved. These are dated results for their respective project versions. [8, 9]

The November 11 load-testing report records a controlled software run using 500 synthetic members and 45,414 requests, with zero recorded errors, incorrect access grants, verification timeouts, or deadline violations. It also records 390 backend integration tests passing. The test ran on an earlier development version of ARBOR, using PostgreSQL 16.14 on a computer with 16 processor cores. Its results hold for that version, mainly card-reader access decisions; they do not establish equivalent performance on the sponsor's server or physical readers. [10]

This document was prepared from repository code and recorded evidence. Database tests were not rerun, and a live sponsor database was not inspected during its preparation. On November 28, 2026 the AWS setup was run in a real AWS account: a new database was created and its migrations applied, a manual snapshot was taken and restored (records made after the snapshot were gone, earlier ones intact), and everything was deleted again. [11] Current deployment state and acceptance must be verified against the release selected for handoff.

### Where the procedures are

| Task | Procedure in the AWS guide [11] |
| --- | --- |
| Start with an empty database | Section 7, "New studio database". No sample member accounts are loaded |
| Move the existing records from the team's server | Section 7, "Moving the existing records". Compare member counts, memberships, policies, certifications and recent payments with the source before going live |
| Apply an update | Section 11. A snapshot is taken first; check the result and the site's health afterwards |
| Restore a backup | Section 12. Then check linked member records, payments, waivers and signed copies, permissions and migration history, and record what was restored, by whom and when |

### Decisions and checks before operational acceptance

| Item | Required sponsor or operator outcome |
| --- | --- |
| Records and ownership | Confirm the authoritative source, records to preserve, hosting owner, and authorized operators. |
| Policies and access | Approve membership terms, prices, permissions, waiver wording, and training requirements. The current annual-compliance migration sets and enforces 365-day waiver and certification validity and shortened existing expiry dates to match. A different period needs a new migration. |
| Recovery | Assign backup ownership, retention, off-site copies, and recovery targets; demonstrate a restore on the intended hosting setup (on AWS, through RestoreFromSnapshot). |
| Payments | Recognize that staff-recorded payments document external transactions. Stripe is restricted to test mode in this release; database billing records do not establish live card processing. |
| Reports | Staff reports use linked records to review memberships, payments, usage, and missing or expiring waivers and certifications. Check representative reports: results depend on accurate source records and the filters the application offers. |
| Rollout and rollback | Record who runs the launch, the release and launch window, who decides to roll back, and what triggers it. |
| Restore rehearsal | Record who rehearsed a restore, when, from which snapshot and release, and what was checked. |
| Staff training | Record who trained staff and who has completed membership issuance, recording external payments, and waiver and training checks. |
| Support and maintenance | Name who handles database updates, backups, recovery and staff questions, how to reach them, and confirm the next maintainer can get the source code. |
| Final acceptance | Verify migrated records, staff/member permissions, reports, and representative workflows. Accept physical reader behavior separately on site. |

### Repository references

Paths below identify the implementation and evidence supporting this overview. Dates identify the recorded checks, not a new certification of the current deployment.

1. `README.md` — project scope, architecture, and release limits.
2. `docs/SPONSOR-HANDOFF.md`; `docs/hosting/compose.yml`; `docs/hosting/arbor.sh` — single-server alternative: installation, private networking, backups, and recovery.
3. `ddl/collaboratory-db-create.sql` — base business tables and relationships.
4. `database/migrations/` — application extensions, integrity constraints, auditing, annual validity, and signed copies.
5. `backend/src/db.ts`; `backend/src/scripts/migrate.ts`; `backend/src/scripts/online-migrations.ts` — transactions, migration control and the follow-up step.
6. `docs/rbac.md`; `backend/src/passwords.ts` — permissions and password hashing.
7. `docs/UNIFIED-ENVIRONMENT.md` — environment inventory and proposed cutover safeguards.
8. `docs/PRIMARY-VERIFICATION.md` — September 8, 2026 verification.
9. `docs/hosting/VALIDATION.md` — October 16, 2026 local hosting validation.
10. `docs/reviews/load-testing-2026-11-11/README.md` and `results.json` — November 11, 2026 software acceptance results.
11. `docs/AWS-DEPLOYMENT.md`; `deploy/aws/arbor.yaml`; `deploy/aws/host/arbor` — planned AWS hosting: RDS database, backups, migrations, and restore.
