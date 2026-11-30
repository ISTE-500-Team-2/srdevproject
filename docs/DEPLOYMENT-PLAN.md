# ARBOR Deployment Plan

**For:** The Collaboratory (The Crafty Studio) and whoever installs and runs ARBOR  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Date:** November 30, 2026  
**Release:** handoff-01 (source package `arbor-source-handoff-01-96941d34.zip`)

This plan covers putting ARBOR into service at The Collaboratory: the studio's own AWS account for the website and database, and the studio's network for the card readers and their gateway. The step-by-step detail is in the companion guides listed in [section 12](#12-reference-documents); this plan says what happens, in what order, who does it and how long it takes.

## Contents

1. [What is being deployed](#1-what-is-being-deployed)
2. [Equipment and people for the installation](#2-equipment-and-people-for-the-installation)
3. [Interaction with other systems](#3-interaction-with-other-systems)
4. [Supporting the operation](#4-supporting-the-operation)
5. [Initializing the system](#5-initializing-the-system)
6. [Retiring existing systems](#6-retiring-existing-systems)
7. [Training plan](#7-training-plan)
8. [Installation procedure](#8-installation-procedure)
9. [Time estimates](#9-time-estimates)
10. [Backout plan](#10-backout-plan)
11. [Future releases](#11-future-releases)
12. [Reference documents](#12-reference-documents)

## 1. What is being deployed

```mermaid
flowchart TB
    User[Members and staff<br/>web browser] -->|HTTPS| CF[CloudFront]
    Pi[Orange Pi gateway<br/>at the studio] -->|HTTPS, signed| CF
    Readers[NFC card readers<br/>ESP32 + PN532] <-->|studio Wi-Fi, signed| Pi
    Email[Brevo or SendGrid] -->|delivery webhooks| CF
    CF -->|website files| S3[(S3 site bucket)]
    CF -->|/api| ALB[Internal load balancer]
    ALB --> EC2[EC2 app server<br/>Node.js / Express in Docker]
    EC2 --> RDS[(RDS PostgreSQL 16<br/>encrypted, private subnets)]
    EC2 --> SM[Secrets Manager]
    EC2 --> CW[CloudWatch logs and alarms]
    EC2 -->|email API| Email
```

| Part | Where it runs |
|---|---|
| Member website and staff workspace (React) | S3, served through CloudFront |
| API (Node.js / Express) | One EC2 server (Graviton, `t4g.small`) in an Auto Scaling group, behind an internal Application Load Balancer that only CloudFront can reach |
| Database | RDS PostgreSQL 16 (`db.t4g.micro`, 20 GB), encrypted, in private subnets with no internet route |
| Card access | NFC readers (ESP32 + PN532) at the studio, connected over Wi-Fi to an Orange Pi gateway, which asks the website about every tap |
| Email | Brevo (free plan) or SendGrid, for sign-up confirmations, password resets and reminders |

Everything in AWS is created by one CloudFormation stack (`deploy/aws/arbor.yaml`) and set up by one command, `npm run aws`, which an AI coding agent or a technician runs. No server accepts SSH; administration is through AWS Systems Manager Session Manager.

## 2. Equipment and people for the installation

### Equipment and accounts

| Item | Details | Provided by |
|---|---|---|
| AWS account | Owned by the studio, used only for ARBOR, on the paid plan, MFA on the root user, budget alert at about $75/month | Studio |
| Email service account | Brevo (free plan, 300 emails a day) or SendGrid, with a sender address someone at the studio reads | Studio |
| Web address (optional) | A subdomain of the studio's domain, and the login to its DNS. Without one, the AWS `cloudfront.net` address is used | Studio |
| Setup computer | Mac, Windows or Linux with Node.js 24 (24.22.1 or later 24.x) and the AWS CLI v2; Mac or Linux for the reader move | Technical contact |
| AI coding agent (recommended) | Claude Code, Codex or similar, run on the setup computer | Technical contact |
| Source package | `arbor-source-handoff-01-96941d34.zip`, with its SHA-256 checksum | Team ARBOR |
| Orange Pi gateway | Orange Pi 4 Pro (4 GB), 32 GB microSD, 5 V / 3 A USB-C power supply, fan, 3D-printed case, Ethernet cable | Team ARBOR (built and tested at RIT) |
| Card reader | ESP32 DevKit V1, PN532 NFC module, red/yellow/green LEDs, 3D-printed case, data-capable micro-USB cable and USB charger | Team ARBOR (built and tested at RIT) |
| Member cards | Any ISO 14443A card or fob (MIFARE, NTAG) | Studio (a few come with the PN532 modules) |
| Studio network | 2.4 GHz Wi-Fi with a password and internet access, no guest or device isolation; router login to reserve fixed addresses; power outlet near each reader; Ethernet or good Wi-Fi near the gateway | Studio |
| Gateway console | HDMI screen and USB keyboard, in case the gateway needs signing in at its own screen | Studio |

### People (roles)

| Role | Who | Installation responsibilities |
|---|---|---|
| Studio owner (sponsor) | The Collaboratory's owner | Opens the AWS and email accounts, chooses addresses and the web address, approves prices, policies and waivers, becomes the first ARBOR administrator, signs off the launch |
| Technical contact | A technician named by the studio, or someone comfortable running an AI agent | Runs the setup (or supervises the agent), handles NEEDS A PERSON steps, adds rooms, moves the readers, practices a restore, keeps the settings file, source package and card-key copy |
| AI coding agent (optional) | Run by the technical contact with limited AWS access (`arbor-agent`) | Creates and updates the stack, builds releases, saves keys the person hands over, runs server commands, reports what the person still has to do |
| Studio administrator | The owner and anyone they choose | Gives staff roles, publishes the terms of service and equipment waiver, sets studio rates and policies, adds equipment and readers |
| Front-desk staff | Studio employees with the **Staff** role | Practice the front-desk tasks before launch (section 7) |
| Instructors | Teachers with the **Instructor** role | Record training and attendance |
| Lawyer | Chosen by the studio | Reviews the terms of service and the Specialized Equipment waiver |
| Team ARBOR | The RIT student team, until December 12, 2026 | Hands over the source package, readers, gateway and gateway password; adds the technical contact's SSH key to the gateway; answers setup questions until the project ends |

## 3. Interaction with other systems

| System | Direction | How | ARBOR's address for it | If it is unavailable |
|---|---|---|---|---|
| Web browsers (members, staff) | In | HTTPS (TLS 1.2+) through CloudFront | Site address | — |
| Orange Pi gateway | In | HTTPS; each request signed with HMAC-SHA256 using the reader's secret, timestamp within 15 seconds, replayed events refused | `/api/devices/decision` (taps and heartbeats), `/api/devices/setup/poll` (guided reader setup) | Readers blink yellow and refuse every card; staff check members in from the member's record |
| NFC readers | Gateway ↔ reader | Studio Wi-Fi; every message signed with a 32-byte link key shared by the reader and the gateway. The reader keeps no list of cards; the website decides every tap | — (the gateway calls each reader at its fixed address) | That reader blinks yellow; staff check in at the desk |
| Brevo or SendGrid | Out and in | Out: the provider's HTTPS email API with an API key. In: delivery reports by webhook (Brevo: bearer token; SendGrid: signed webhook) | `/api/webhooks/brevo` or `/api/webhooks/sendgrid` | Emails wait in ARBOR's outbox and are retried; new members can't confirm their accounts until email works |
| Stripe (test mode only) | Out and in | Checkout through Stripe's API; results by signed webhook. Live keys are refused by the app | `/api/webhooks/stripe-studios` | Not used on the studio's real site: payments are taken at the front desk and recorded by staff |
| Front-desk payment methods | None | Cash or the studio's card terminal, outside ARBOR. Staff record each payment in ARBOR with its method and a reason | — | — |
| DNS provider / Route 53, ACM | Setup only | Certificate validation record and a CNAME to CloudFront (created automatically when the domain is in Route 53) | — | The certificate can't renew if the validation record is removed |
| AWS Secrets Manager | App reads at start | Database password, sign-in (JWT) key, card key, email and Stripe keys | — | The app won't start |
| CloudWatch and SNS | App and AWS write | Logs kept 30 days; alarms emailed to the alert address | — | — |
| CodeBuild and ECR | Each release | Builds the server image and website from the source package | — | Releases can't be built; the running site is unaffected |
| Staff reports | Out | CSV downloads from the staff workspace | — | — |

Internal background jobs run inside the app on timers: the email outbox and reminders, pending sign-up cleanup, reader health checks, retiring superseded policies, refund and checkout reconciliation, and reader event cleanup. They need no separate scheduler.

## 4. Supporting the operation

### Systems

| What | How it works | Kept |
|---|---|---|
| Automatic database backups | RDS daily backups plus transaction logs; restore to any minute | 14 days (`BackupRetentionDays`) |
| Snapshot before every database change | Taken by `npm run aws -- deploy` (or `sudo arbor migrate`) before migrations | Until deleted |
| Manual snapshot | `npm run aws -- server backup` | Until deleted |
| Final snapshot | Taken by CloudFormation when the database is replaced or the stack deleted | Until deleted |
| Card key copy | Copied by hand from Secrets Manager into the studio's private recovery files at launch; no backup includes it | As long as backups are kept |
| Gateway backup | Private copy of the Pi's controller folders, keys and service files, made after the reader move; USB backup of each reader's chip | Off the gateway, kept by the technical contact |
| Source packages | Each release's `.zip`; an older backup can only be restored with the release it was taken under | As long as that release's backups are kept |
| Settings file | `.local/aws/settings.json` (no secrets), records the site's settings for the next update | Kept by the technical contact |
| Monitoring | Alarms by email: no healthy app server for 5 minutes, more than 20 server errors in 5 minutes, database CPU over 80% for 15 minutes, database under 2 GB free | — |
| Self-healing | A failed app server is replaced automatically; a release that fails its checks rolls back on its own | — |

**ETL and data movement.** ARBOR has no ETL jobs and no feeds to other systems. All records are entered through ARBOR's own screens. Staff reports can be downloaded as CSV for the studio's own bookkeeping. Copies of backups to another AWS region or account are optional and done by hand (**RDS → Snapshots → Copy**).

### Procedures

| When | Procedure | Who |
|---|---|---|
| Daily | Front-desk work in ARBOR; check out members at closing; cancel out-of-hours bookings | Staff |
| When an alarm arrives | `npm run aws -- status` and `npm run aws -- server logs 200`, then the AWS guide's troubleshooting table | Technical contact |
| Monthly | Stack update with unchanged settings (`npm run aws -- deploy` with the same package), which replaces the server with a patched operating system; RDS applies minor PostgreSQL updates in its Sunday window | Technical contact |
| Monthly | Run a few staff reports and compare totals with the studio's own records; delete snapshots no longer needed | Administrator, technical contact |
| Each new release | `npm run aws -- deploy` with the new package (snapshot, migrations, rolling update); keep the previous package until the new one has proved itself | Technical contact |
| Yearly | Developer visit to update ARBOR's own software (Node.js and packages), and to review waivers and certifications (they expire after 365 days) | Developer, administrator |
| Once, before launch, and after major changes | Practice a backup restore and record who did it, when, from which snapshot and release, and what was checked | Technical contact |
| Before February 28, 2029 | Move the database to a newer PostgreSQL version, or AWS adds Extended Support charges (about $146 a month) | Developer |
| When staff leave | Remove their roles in ARBOR; remove their AWS sign-in and gateway SSH key if they had them | Administrator, technical contact |

### People (roles)

| Role | Ongoing responsibilities |
|---|---|
| Studio owner | Approves anything that deletes data, restores a backup, raises the monthly cost or replaces the card key; decides recovery targets and who may run a restore |
| Technical contact | Monthly updates, alarms, backups and restores, releases, rooms and studio list changes in the database, reader and gateway repairs |
| Administrator | Staff roles, equipment, waivers and policies, studio rates, readers |
| Staff | Memberships, day passes, payments, refunds, check-in and check-out, card enrollment |
| Instructors | Class attendance and training records |
| Developer (hired as needed) | Bug fixes, new features, yearly software updates, the PostgreSQL upgrade |

## 5. Initializing the system

### Configuration parameters

Set in `.local/aws/settings.json` by the agent, or as stack parameters in the AWS console.

| Parameter | Value for the studio | Notes |
|---|---|---|
| Stack name | `arbor` | Prefixes every resource |
| Region | `us-east-1` (N. Virginia) | Needed for an automatic certificate on the studio's own domain |
| `ImageTag` | Blank on the first pass, then the tag printed by the build (for example `handoff-01-96941d34`) | |
| `DatabaseSetup` | `new` | The studio starts with a new database; nothing is restored |
| `RestoreDumpKey`, `RestoreFromSnapshot` | Blank | Used only for a restore |
| `DomainName`, `HostedZoneId`, `CertificateArn` | The studio's address, or blank to use the `cloudfront.net` address | |
| `AppTimeZone` | `America/New_York` | |
| `StudioContactEmail`, `StudioContactPhone` | The studio's contact details (the team's punch list names `info@thecollaboratory.com` in place of the template's default Yahoo address) | Shown on each member's profile page |
| `EmailFrom`, `EmailReplyTo`, `EmailFromName` | The studio's sender address and name (default name *The Crafty Studio*) | The sender must be verified with the email service |
| `EmailPostalAddress` | 1449 Wiseburg Road, White Hall, Maryland 21161 | Printed at the foot of every email; confirm with the studio |
| `EmailProvider` | `brevo` (or `sendgrid`) | |
| `EmailEnabled` | `false` until the email key is saved, then `true` | |
| `InstanceType` | `t4g.small` | |
| `DatabaseInstanceClass`, `DatabaseStorageGiB` | `db.t4g.micro`, 20 | Storage grows by itself when full |
| `DatabaseMultiAz` | `false` (`true` adds a standby copy, about $14/month) | |
| `BackupRetentionDays` | 14 | |
| `DeletionProtection` | `true` | |
| `AlertEmail` | The studio's alarm address | Confirm the subscription email within 48 hours |
| `CloudFrontPrefixList` | The `com.amazonaws.global.cloudfront.origin-facing` prefix list ID for the region | Filled in by the tool |

**Secrets.** The stack generates the database password, the sign-in (JWT) key and the card key. The email API key and webhook token come from the studio's email account and are saved with `npm run aws -- secret …`, never typed into chat or committed. Stripe keys are left out on the real site.

### User accounts

| Account | How it is created |
|---|---|
| AWS root user | Studio owner, at sign-up; MFA on; not used for setup |
| AWS administrator sign-in | Owner creates one for the technical contact (IAM user with MFA); kept while they look after the site |
| `arbor-agent` IAM user | Created from `deploy/aws/agent-access.yaml` for the AI agent; its access key is deleted when setup is done and remade when needed |
| First ARBOR administrator | Owner signs up and confirms their email; then `npm run aws -- server promote-owner <owner's email>` |
| Staff, instructors, administrators | Each person signs up and confirms their email; an administrator assigns roles under **Members → Roles → Change** |
| Members | Sign up themselves and confirm by email; staff can't create accounts |
| Gateway access | The technical contact's SSH key is added to the Orange Pi by Team ARBOR before December 12; the `orangepi` password is handed over privately |

No sample or demonstration accounts are created.

### Data

| Data | Starting state | Action before launch |
|---|---|---|
| Schema | All 79 database migrations applied by the server on first start | — |
| Starting catalog | Plans and prices (for example Monthly membership $95, Day pass $25), certifications ($20 training fee each), class templates, equipment, roles and permissions, the `Collaboratory` building, eight studios | Administrator reviews and corrects every value |
| Rooms | None | Technical contact adds the studio's rooms with `sudo arbor psql` (no screen for this) |
| Studios | Eight, without rates | Administrator sets each rate and cancellation policy |
| Equipment | Values used during the project | Remove machines the studio doesn't have; check names, rates and training requirements |
| Terms of service | Published, with notes for legal review | Publish the lawyer-reviewed version (16,000 plain-text characters at most) |
| Specialized Equipment waiver | None | Upload the lawyer-reviewed waiver; required before lathes and CNCs can be booked |
| Classes | Descriptions only | Schedule real sessions once rooms and instructors exist |
| Readers and cards | None | Add each reader in the website during the reader move; staff enroll members' cards afterwards |
| Members and history | None | No data is migrated: the RIT server held only test and demonstration accounts |

## 6. Retiring existing systems

### The RIT demonstration server

During the project ARBOR ran on a virtual machine at RIT (`collaboratory.webdev.gccis.rit.edu`). It held only test and demonstration accounts, so nothing moves to the studio's site and nothing needs to be archived for the studio. Team ARBOR loses access to RIT's network on December 12, 2026.

| Step | When | Who |
|---|---|---|
| Hand over the readers and gateway, with backups of the gateway's settings and each reader's chip, the reader firmware updated to 1.9.1, and the gateway password | Before December 12, 2026 | Team ARBOR |
| Point the gateway at the studio's site with `move_gateway.py apply` (this ends its use of the RIT server) | During the reader move | Technical contact |
| Pause the RIT server's automatic deployer so no further releases go out | After the hand-over | Team ARBOR |
| Stop relying on the RIT address: no studio link, email or reader points to it | Before launch | Technical contact |

### Development services on the gateway

The Orange Pi still runs services from development. During the move, `arbor-reader-network` and `arbor-reader-setup` are switched off (`systemctl --user disable --now`). `arbor-connectivity` and `arbor-reader-bridge` (an earlier gateway version) and the logging and screen services (`arbor-reader-watch`, `arbor-console-sampler`, `arbor-console`) do not affect the readers; their code lives only on the Pi, so copy it off before ever reimaging the card. The smaller ESP32-C3 development reader is not part of the studio's setup.

### The studio's own systems

None. The Collaboratory is a new facility, and the sponsor's notes record that it had no existing management system, no members yet, no waiver templates and no access-control hardware. ARBOR is a new installation: there is no membership list, booking calendar, waiver archive or door system to convert, run in parallel or switch off.

## 7. Training plan

Training happens on the studio's real site after it is set up and before members are invited, using test member accounts with addresses the studio controls. The steps are the ones in **Start Here**, *At the front desk* and *Before inviting members*, which each trainee keeps as their reference.

| Audience | What they learn | Materials | Method | Time |
|---|---|---|---|---|
| Studio owner / administrator | Giving roles; publishing the terms and waivers; setting studio rates and policies; adding and removing equipment; adding readers; reviewing the change log and reports | Start Here | Walkthrough with the technical contact, then doing each task once | 2 hours |
| Front-desk staff | Selling memberships and day passes; recording payments and refunds; check-in and check-out; enrolling and revoking cards; booking, cancelling and moving reservations; studio rental holds; linking minors to sponsoring adults; what to do when a reader or the website is down | Start Here, *At the front desk* | Hands-on: each staff member completes every task once with a test member, watched by the administrator | 2 hours per person |
| Instructors | Scheduling sessions; recording attendance; recording training on a member's record; cancelling a class | Start Here, *At the front desk* (Training, Cancelling a class session) | Hands-on with a test member | 1 hour |
| Technical contact | Setup with the agent or by hand; monthly update; release and rollback; backup and restore; alarms and logs; adding rooms; the reader move and reader repairs | Setting Up ARBOR on AWS, Hardware Guide, Source Handoff | Doing the full test setup (section 8, phase 2), including a practice restore and a rollback | 1 day, during the test setup |
| Members | Signing up and confirming their email; signing the terms; booking; checking out when they leave | The website itself | Staff help each new member at the desk on their first visit | A few minutes each |
| Developer (when hired) | Running ARBOR locally, tests, code layout, making a source package | Get Started, Backend Guide, Source Handoff | Self-guided | 1 day |

**Sign-off.** Before launch the administrator records who was trained, on what, and when, and confirms each front-desk worker has practiced issuing a membership, recording a payment and a refund, checking a member in and out, and enrolling a card. Test bookings and holds are cancelled and test payments marked void before members are invited.

## 8. Installation procedure

References are to **Setting Up ARBOR on AWS** (AWS §), the **Hardware Guide** (HW §) and **Start Here** (SH).

### Phase 1: Hardware hand-over (before December 12, 2026)

| # | Step | Who | Reference |
|---|---|---|---|
| 1.1 | Studio names its technical contact; they send their SSH public key | Studio owner | SH, *Before December 12* |
| 1.2 | Add the key to the gateway; the technical contact signs in once from RIT's network | Team ARBOR, technical contact | HW §7, *Before the hardware leaves RIT* |
| 1.3 | Back up the gateway's settings and each reader's chip; flash firmware 1.9.1 | Team ARBOR | HW §5, §7 |
| 1.4 | Hand over the gateway password privately and show it working at the gateway's screen | Team ARBOR | SH |
| 1.5 | Pack and deliver the gateway, power supply, Ethernet cable, readers and USB cables | Team ARBOR | HW §7 |
| 1.6 | Deliver the source package and its checksum; the studio checks the checksum | Team ARBOR, technical contact | Source Handoff §1 |

### Phase 2: Accounts

| # | Step | Who | Reference |
|---|---|---|---|
| 2.1 | Open the AWS account (paid plan), MFA on the root user, budget alert. Allow a day or two for AWS to unlock it | Studio owner | AWS §4 |
| 2.2 | Create the technical contact's administrator sign-in | Studio owner | AWS §4 |
| 2.3 | Create the `arbor-agent-access` stack, the `arbor-agent` user and its local profile | Technical contact | AWS §2 |
| 2.4 | Choose the sender, reply-to, contact and alarm addresses and the web address | Studio owner | SH |
| 2.5 | Open the Brevo account and verify the sender | Studio owner | AWS §9 |

### Phase 3: Test setup

| # | Step | Who | Reference |
|---|---|---|---|
| 3.1 | Start the agent in the unzipped package folder with the prompt in AWS §2; answer its setup questions | Technical contact | AWS §2 |
| 3.2 | `npm run aws -- deploy`: first pass (network, database, build pipeline), build, second pass (servers, load balancer, CloudFront) | Agent | AWS §5–§8 |
| 3.3 | Save the email key and webhook token; turn email on | Technical contact, agent | AWS §9 |
| 3.4 | Sign up with a real address and confirm the email arrives | Technical contact | AWS §16 |
| 3.5 | Practice a backup and restore, and a release rollback; record who, when and what was checked | Technical contact | AWS §11, §12 |
| 3.6 | Delete the test stack, its buckets and snapshots | Technical contact | AWS §16, *Removing everything* |

### Phase 4: Production setup

| # | Step | Who | Reference |
|---|---|---|---|
| 4.1 | Update the settings file with the final web address and settings; `npm run aws -- deploy` | Agent | AWS §2 |
| 4.2 | Add the DNS records the tool prints (unless the domain is in Route 53) | Studio owner or technical contact | AWS §8 |
| 4.3 | Save the email key and webhook token for the real site; point the email webhook at the real address; turn email on | Technical contact, agent | AWS §9 |
| 4.4 | Confirm the alarm subscription email | Studio owner | AWS §2 |
| 4.5 | Owner signs up; `promote-owner` makes them administrator | Studio owner, agent | AWS §10 |
| 4.6 | Copy the card key into the studio's private recovery files | Technical contact | AWS §16 |
| 4.7 | Add the studio's rooms | Technical contact | AWS §7 |

### Phase 5: Studio configuration

| # | Step | Who | Reference |
|---|---|---|---|
| 5.1 | Staff and instructors sign up; give roles | Administrator | SH, *Once the website is up* |
| 5.2 | Review plans, prices, certifications, equipment and class templates | Administrator | SH, *Before inviting members* |
| 5.3 | Publish the lawyer-reviewed terms of service; upload the equipment waiver | Administrator, lawyer | SH |
| 5.4 | Set studio rates and policies; schedule the first classes | Administrator | SH |

### Phase 6: Reader move

| # | Step | Who | Reference |
|---|---|---|---|
| 6.1 | Put the gateway on the studio network with a reserved address; check it reaches the site | Technical contact | HW §7, *Moving*, step 1 |
| 6.2 | Switch off the development reader services | Technical contact | Step 2 |
| 6.3 | Join each reader to the studio Wi-Fi; reserve its address | Technical contact | Step 3 |
| 6.4 | `move_gateway.py plan` and `check` | Technical contact | Step 4 |
| 6.5 | Add each reader in the website; save its secret on the gateway; `move_gateway.py apply` | Administrator, technical contact | Step 5 |
| 6.6 | Check each reader; unplug each once and check it recovers | Technical contact | Step 6, HW §8 |
| 6.7 | Enroll a test member's card; check allowed and refused taps in **Tap history**; make the private gateway backup | Staff, technical contact | Step 7 |

### Phase 7: Training and launch

| # | Step | Who | Reference |
|---|---|---|---|
| 7.1 | Train the owner, staff and instructors | Technical contact, administrator | Section 7 |
| 7.2 | Launch checks: owner signs in; new sign-up through the final address; a membership sold and a test member checked in at a reader; Stripe keys absent; a few reports checked | Technical contact, administrator | AWS §16, Database Overview §5 |
| 7.3 | Sign-off by the studio owner, readers signed off separately | Studio owner | Database Overview §5 |
| 7.4 | Invite members | Studio owner | — |
| 7.5 | Delete the `arbor-agent` access key and any AWS sign-in the studio isn't keeping | Technical contact | AWS §2 |

## 9. Time estimates

*Measured* times come from the full setup run in a real AWS account on November 28, 2026; the others are the team's estimates.

| Phase | Work | Elapsed | Basis |
|---|---|---|---|
| 1. Hardware hand-over | 2 hours | Before December 12, 2026 | Estimate |
| 2. Accounts | 1 hour 15 minutes | 1–2 days (AWS account unlock) | Estimate (SH) |
| 3. Test setup, practice restore and teardown | An afternoon | Same day | First setup 30–45 min (measured: 9 min first pass, 2 min build, 16 min second pass); restore about 20 min (measured); teardown about 15 min |
| 4. Production setup | 1–2 hours | Same day, plus DNS propagation | 30–45 min setup (measured), the rest estimate |
| 5. Studio configuration | About 4 hours, plus the lawyer's review | Depends on the lawyer | Estimate (SH: review an afternoon, terms an hour, bookable an hour, classes an hour) |
| 6. Reader move | Half a day per gateway and first reader; 30 minutes per further reader | One visit | Estimate |
| 7. Training and launch | About 1 day | 1–2 days | Estimate (section 7) |
| **Total** | **About 3–4 working days** | **1–2 weeks** | |

| Recurring task | Time |
|---|---|
| Monthly update | About 10 minutes, mostly waiting |
| Release update | 15–20 minutes (build 2–5, rollout about 10) |
| Rollback to the previous release | About 10 minutes |
| Restore a snapshot | About 20 minutes (measured); a point-in-time restore an hour or more |

## 10. Backout plan

| Stage | Trigger | Backout | Data impact | Decides |
|---|---|---|---|---|
| Test setup | Any failure | Fix the cause and rerun `npm run aws -- deploy` (each step is safe to repeat); if the stack is stuck in `ROLLBACK_COMPLETE`, delete it and start again | None (test data only) | Technical contact |
| First production setup | The stack fails to create or the site fails its checks | CloudFormation rolls the failed step back on its own. Fix and redeploy, or delete the stack and start again | None: no members yet | Technical contact |
| Before members are invited | Launch checks fail, or the studio isn't ready | Don't announce the site or invite members until the checks pass. There is no older system to fall back to (section 6) | None | Studio owner |
| Release update | The new server fails setup or health checks, or migrations aren't applied | Automatic: CloudFormation keeps the old server running and rolls the update back | None | — |
| Release update | Problems found after a successful update | `npm run aws -- rollback <previous tag>`. Database changes stay applied; releases are written to run on the newer schema. Don't restore a backup to undo a release | None | Technical contact, with the owner |
| Lost or damaged records | Records wrong after a release or a mistake | Announce a maintenance window, stop activity, restore a snapshot or point in time with `RestoreFromSnapshot` (AWS §12), review waiting emails before turning email back on | Everything after the chosen snapshot is lost | Studio owner |
| Reader move | A reader or the gateway doesn't work at the studio | Restore the files `move_gateway.py` saved (`*.before-move-<time>`); restore a reader's chip from its USB backup. Staff check members in at the desk meanwhile | None | Technical contact |
| After launch, reader failure | A reader or the gateway fails | Staff check members in from the member's record; rebuild the gateway from its private backup (HW §6) | None | Technical contact |
| Web address change | Sign-in fails at the new address | Update the stack with the previous `DomainName` / `CertificateArn` | Pending confirmation and reset links must be started again | Technical contact |
| Site deleted | Stack deleted by mistake | Rebuild a new site and restore the final snapshot; put the saved card key back (AWS §16, *Bringing a removed site back*) | Members sign in again | Studio owner |

The RIT demonstration server is not a backout target: it holds only demonstration data, and the team's access ends December 12, 2026.

## 11. Future releases

None of these are scheduled; each needs a developer the studio hires.

| Item | Why |
|---|---|
| Live online card payments | The sponsor allowed staff to record payments by hand at first, with card processing later. Checkout is built for Stripe test mode only and live keys are refused; it needs a code change to accept live keys and testing with real charges. The sponsor planned to use Square or other hardware compatible with Stripe at the desk |
| Automatically renewing memberships | Desk-sold memberships don't renew by themselves; staff renew them from the member's record |
| Door and machine control | Readers show the decision with lights only; no door strike or machine relay is connected. Needs hardware and a controller change |
| Workshop fees | ARBOR charges a fee only for certification training; other class fees are collected outside it |
| Opening hours and closed days | Requested by the sponsor (general access 24/7, trained-equipment access 6 a.m. to 11 p.m., configurable closures). Today members can book any hour of any day and staff cancel out-of-hours bookings by hand |
| Automatic no-show penalties | Requested as a later phase. Class attendance records no-shows today; nothing is charged or blocked automatically |
| Annual memberships and more tiers | Named by the sponsor as possible future options |
| Multi-factor sign-in for administrators | Wanted by the sponsor if possible; not built |
| Screens for rooms and studios | Rooms and the studio list can only be changed in the database today |
| Configurable validity periods | Waivers and certifications expire after a fixed 365 days |
| Configurable booking rules | Cancellation windows, class size (15), whole-hour bookings and 15-minute gaps are fixed |
| Class cancellation emails | Cancelling a session doesn't email the roster |
| Check-out by card tap | A tap at the entrance starts a visit but never ends it |
| Shared sign-in rate limits | Needed before running more than one app server |
| Gateway code in the repository | The gateway's logging and screen services exist only on the Orange Pi |
| More readers | Built to the same design from the Hardware Guide's parts list; there are no spares |
| Yearly software updates | Node.js and package updates, released through the normal update procedure |
| PostgreSQL upgrade | Before February 28, 2029, when AWS standard support for PostgreSQL 16 ends |
| Secondary requirements not confirmed with the sponsor | Event and guest check-in, group or corporate memberships, more than one location, student-ID cards, other languages |

New releases arrive as a new source package and are installed with `npm run aws -- deploy`, which takes a snapshot, applies database changes and rolls the new release out without downtime (section 4).

## 12. Reference documents

| Document | Covers |
|---|---|
| Start Here | The studio's decisions, setup order, front-desk procedures, costs and limits |
| Setting Up ARBOR on AWS (`docs/AWS-DEPLOYMENT.md`) | Setup with an agent or by hand, releases, backups, restores, troubleshooting, removal |
| ARBOR Database Overview (`docs/SPONSOR-DATABASE-OVERVIEW.md`) | What the database holds, backups, launch decisions |
| Hardware Guide (`docs/HARDWARE-GUIDE.md`) | Parts, wiring, firmware, gateway, adding and moving readers |
| Source Handoff (`docs/SOURCE-HANDOFF.md`) | Checking the package, recovery, known limitations |
| Backend Guide (`docs/BACKEND-GUIDE.md`) | Architecture, configuration, integrations, troubleshooting |
| Get Started (`docs/GET-STARTED.md`) | Running ARBOR on a developer's computer |
