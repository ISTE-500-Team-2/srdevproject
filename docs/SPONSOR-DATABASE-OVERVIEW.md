# ARBOR Database Overview

**Prepared for:** The Collaboratory  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Date:** November 28, 2026

## 1. What the database is for

ARBOR keeps its records in one database: member accounts, memberships and day passes, payments, reservations, training, signed waivers and card taps. Because these records are linked, staff see a member's whole history in one place.

Before ARBOR approves a booking or a card tap, its server checks the rules for that booking or reader in the database: the member's account status, their membership or pass, and, where the machine or reader needs them, signed waivers and training. Machines check waivers only if they're marked as needing one, and booking a studio rental needs an active monthly membership but doesn't check waivers. A studio's reader needs a current membership or day pass, the signed terms, and a current paid rental for that studio.

The database also:

- refuses two overlapping bookings for the same machine or room, even when both requests arrive at the same moment;
- keeps a log of every staff change and every card tap, so you can look back at who did what;
- is backed up every day on AWS. You still need to test a restore (section 4).

ARBOR uses **PostgreSQL 16**. On AWS it runs as an Amazon RDS database with encrypted storage, on a private network with no route to the internet. Only ARBOR's own server can connect to it, and that connection is encrypted, and ARBOR confirms it has reached the real database. ARBOR can also run on a single server, but that setup isn't covered here.

The card readers talk to the same ARBOR server as the website, so a tap is checked against the same records a staff member sees. How the physical readers behave at the studio still needs its own sign-off (see the hardware guide in the source code).

<!-- pagebreak -->

## 2. What it stores

| Area | What it holds | Main tables |
| --- | --- | --- |
| Accounts and permissions | Who each person is, whether their account is active, and what their role lets them do | `user`, `role`, `user_role`, `permission`, `role_permission` |
| Memberships and day passes | The plans you offer, and each member's membership or pass and its dates | `membership_tiers`, `user_membership`, `day_pass` |
| Payments | Amounts, status, who took the payment, and which membership or billing period it was for | `payment`, `app_membership_billing`, `app_membership_invoice` |
| Spaces and bookings | Buildings, rooms, studios and equipment, and every booking | `building`, `room`, `equipment`, `reservation`, `app_studio_rental` |
| Waivers | Each version of a waiver, who signed which version, and a copy of what they signed | `waiver`, `user_waiver`, `app_signed_waiver_copy` |
| Training | Certifications, who holds them and until when, classes and who enrolled | `certifications`, `user_certifications`, `app_training_class`, `app_training_enrollment` |
| Visits and readers | Check-ins, the card readers and every decision a reader asked for | `check_in`, `app_facility_visit`, `app_access_reader`, `app_device_access_event` |
| History and email | The staff change log, emails waiting to go out, and which database updates have been applied | `app_staff_audit`, `app_notification_outbox`, `app_migration` |

### How the records connect

![One account links to many memberships, payments, reservations, and waiver signatures.](assets/database-account-map.svg)

Each member account can have any number of memberships, payments, reservations and waiver signatures. A payment can point to the membership it paid for, a reservation points to a machine or room, and a waiver signature points to the exact version of the waiver that was signed. Members also have check-ins and certifications, and class enrollments record the training they've taken.

Plans and certification types are defined once and shared. When a member gets a plan, ARBOR keeps a copy of its terms and price at that moment, so changing a price later doesn't change what an existing member agreed to.

<!-- pagebreak -->

## 3. Keeping records accurate and private

### Correct records

- Every record that points to another (a booking to a member, a payment to a membership) must point to one that exists.
- An email address can belong to only one account, whatever its capitalization.
- A booking's end has to be after its start, and two pending or confirmed bookings for the same machine or room can't overlap. The database enforces this itself, so it holds even when two people book at once.
- Changes that belong together are saved together or not at all. Issuing a membership saves the membership, its payment and the log entry in one step, so you never end up with half of it.
- If a payment provider sends the same event twice, or a staff member's screen is out of date when they save, ARBOR notices instead of recording it twice or overwriting someone else's newer change.

### Privacy and access

Members can see their own records. Staff screens need the matching permission, and ARBOR rechecks a person's roles on every request, so removing a role takes effect right away. Passwords are scrambled one way (as bcrypt hashes) and never stored as readable text.

On AWS, database passwords and other keys are kept in AWS Secrets Manager, and the database, its backups and the stored keys are all encrypted. Backups hold members' personal details, so only the people who run the website should have access to them.

### The change log

ARBOR logs staff actions. The database also records which tables changed and when, without copying passwords or whole records into the log. Normal use can't edit or delete log entries. An account with full control of the database could still turn that protection off. On AWS, ARBOR's own database account is one of those, so the log guards against mistakes, not against someone who controls the server.

Waiver signatures are kept with a copy of the document as it was signed. Signatures from before we started storing copies don't have one, and the original wording can't always be rebuilt for them, so check those individually if you need them.

<!-- pagebreak -->

## 4. Running and looking after it

### Database updates

Each ARBOR release can include changes to the database's structure. ARBOR applies the main set of changes together, so if one fails none of that set is saved, and keeps a record of each one with a fingerprint, so an update that was changed after being applied is refused. A few slow changes (building indexes, checking existing rows, and two large data updates) run right after, without blocking the site. On AWS, before applying database changes to a running site, ARBOR takes a database snapshot, and a new release won't start until its database changes are in place.

If those follow-up changes fail, the main ones stay applied, and running the update again finishes the rest. So after every update, check that the command reported success and that the site works.

A brand-new database starts with no member accounts, but it does come with starting plans and prices, studios, equipment, the terms of service (but no equipment waiver), certifications, class templates, and roles and permissions. Review all of these before you open to members. It has no rooms, and there's no screen for adding them: whoever runs the website adds your rooms in the database before rooms can be booked or classes scheduled. Studios are a fixed list of eight; an administrator sets each one's rate and cancellation policy, and adding or renaming a studio is also done in the database. The terms of service members sign is already switched on, with wording you need to review first.

### Backups and restores

On AWS, the database is backed up automatically every day, and you can restore it to any minute in the last 14 days (the **BackupRetentionDays** setting in AWS). ARBOR also takes a snapshot before applying database changes, whenever whoever runs the site takes one by hand (`npm run aws -- server backup`), and when the database is replaced or removed. Those snapshots stay until you delete them. All of them stay in the same AWS account and region unless you copy them elsewhere.

A snapshot taken before a release changed the database can only be restored with that release, so keep the source package of every release whose backups you keep, and note the release with each manual snapshot. A restore builds a new database from a snapshot, and anything written after that snapshot is lost. Afterwards, check that members, memberships, payments, signatures (including opening a signed copy), permissions and the list of applied database updates all look right.

Decide with whoever runs the website how much recent data you could afford to lose and how quickly the site has to be back after a failure. We haven't set those targets for you. As set up, you can go back to any minute in the last 14 days. Restoring a saved backup took about 20 minutes in our test; going back to a chosen minute has extra steps, wasn't tested, and is best planned as an hour or more. Whoever runs the website does it in the AWS console. Decide too whether you want copies of backups in another AWS region or account (copies outside AWS need separate export work).

### Moving the records from RIT

At RIT, test, demonstration and real records are kept in different places, and the database names don't tell you which is which. Before anything is moved, and before December 12, 2026, we'll agree with you which records are real. The move copies the whole RIT database, so test accounts we agree to drop are closed on the new site afterwards, before launch. The move copies the database once, from one export; anything changed at RIT afterwards isn't carried over. Pay particular attention to accounts, card enrollments, payment references and waiver versions when you check the result.

### Who does what

Someone at the studio, or someone you hire, needs to look after backups, keep an eye on the site's health and disk space, apply updates and practice restores. Day to day, these are kept up to date through ARBOR's own screens: staff look after plans and prices, an administrator handles roles, equipment, waivers and policies, and an administrator or instructor records training.

<!-- pagebreak -->

## 5. What's been tested and what you need to decide

### What we tested

- **September 8:** we checked that a membership is issued in one step and a repeated request isn't counted twice, that outdated edits are refused and two people can't book the same slot, and that waiver versions are kept. We also checked that database updates can be run again safely and records survive a restart.
- **October 16:** we restored a database backup into a separate, empty database and checked the update history and audit log came through. There were 19 database updates then; there are 79 now.
- **November 11:** a load test with 500 made-up members and 45,414 requests, mostly card-reader decisions, had no errors and no wrong access decisions, and all 390 backend integration tests passed. It ran on an earlier version of ARBOR on a 16-core computer, not on AWS or real readers.
- **November 28:** we set ARBOR up in a real AWS account, created a new database, took a snapshot and restored it (records made after the snapshot were gone and earlier ones were intact), then deleted everything.

We haven't run these tests against a live studio database. Before launch, have whoever sets up the website do the test setup, the sign-up email check and the practice restore in **Setting Up ARBOR on AWS** (sections 12 and 16).

### Where the steps are

All of these are in **Setting Up ARBOR on AWS**:

| Task | Section |
| --- | --- |
| Start with an empty database | 7, "New studio database" |
| Move the existing records from RIT | 7, "Moving the existing records". Before going live, compare member counts, memberships, policies, certifications and recent payments with the RIT site |
| Apply an update | 11. A snapshot is taken first; check the result and the site afterwards |
| Restore a backup | 12. Then check the records listed in section 4 above, and write down what was restored, by whom and when |

### Before you go live

| Item | What to settle |
| --- | --- |
| Records and ownership | Which records are real, which to keep, who owns the hosting, and who may run it |
| Policies | Membership terms, prices, permissions, waiver wording and training requirements. Waivers and certifications last 365 days; changing that needs a software change |
| Backups | Who looks after them, how long they're kept, whether there are copies in another AWS region or account, and your recovery targets. Do one practice restore on AWS, and note who did it, when, from which snapshot and release, and what they checked |
| Payments | Payments staff record in ARBOR are notes of money taken outside it. Stripe is in test mode in this release, so no real cards are charged |
| Reports | Run a few staff reports and check their totals against your own records |
| Launch and rollback | Who runs the launch and when, who can call a rollback, and what would trigger one |
| Staff training | Who trained staff, and who has practiced issuing memberships, recording payments, and checking waivers and training |
| Support | Who handles updates, backups, restores and staff questions, and how to reach them. Confirm the next maintainer has the source code |
| Sign-off | Check moved records, permissions, reports and everyday tasks. Sign off the card readers separately, at the studio |

### Where to look in the source code

For whoever maintains ARBOR next, these files hold the details behind this overview:

- `ddl/collaboratory-db-create.sql` and `database/migrations/`: the tables, rules, change log, 365-day validity and signed copies
- `backend/src/db.ts`, `backend/src/scripts/migrate.ts` and `backend/src/scripts/online-migrations.ts`: saving changes together, and how database updates run
- `docs/rbac.md` and `backend/src/passwords.ts`: permissions and password hashing
- `docs/AWS-DEPLOYMENT.md`, `deploy/aws/arbor.yaml` and `deploy/aws/host/arbor`: the AWS database, backups, updates and restores
- `docs/PRIMARY-VERIFICATION.md` (September 8), `docs/hosting/VALIDATION.md` (October 16) and `docs/reviews/load-testing-2026-11-11/` (November 11): the test results above
- `docs/UNIFIED-ENVIRONMENT.md`: where the different sets of records live at RIT
