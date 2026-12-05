<h1 align="center"><a href="#readme"><img src="docs/assets/readme-banner.svg" alt="ARBOR for The Collaboratory" width="100%"></a></h1>

ARBOR is the membership and access system for The Collaboratory, a makerspace in
White Hall, Maryland. Members use it to sign up, book equipment and sign waivers,
and staff use it to run the studio, with permissions set per role. NFC card readers
on the doors and machines check every tap with the API before letting anyone in.

<p align="center"><a href="https://github.com/ISTE-500-Team-2/srdevproject/actions/workflows/mvc-verify.yml"><img src="https://github.com/ISTE-500-Team-2/srdevproject/actions/workflows/mvc-verify.yml/badge.svg?branch=main" alt="Tests on main"></a></p>

<p align="center"><a href="#engineering-highlights"><b>Highlights</b></a> · <a href="#obsidian-reader-board"><b>OBSIDIAN board</b></a> · <a href="#architecture"><b>Architecture</b></a> · <a href="#run-the-demo"><b>Run the demo</b></a> · <a href="#documentation"><b>Docs</b></a></p>

## Features

### Members

<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme-home-devices-dark.webp"><img src="docs/assets/readme-home-devices-light.webp" alt="The member home page on a laptop and a phone: waivers to sign, reservations, check-in status and membership access" width="100%"></picture></p>

<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme-equipment-devices-dark.webp"><img src="docs/assets/readme-equipment-devices-light.webp" alt="The member Equipment page on a laptop and a phone, listing the 3D printer, laser engraver, lathe and CNC machine" width="100%"></picture></p>

- Create an account and confirm their email
- Check memberships, day passes and past payments
- Sign required waivers and see their certifications
- Book equipment, rooms and monthly studios, or enroll in a class
- See whether they can get in, and whether they're checked in

### Staff

<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme-staff-today-laptop-dark.webp"><img src="docs/assets/readme-staff-today-laptop-light.webp" alt="The staff Today page on a laptop, showing each machine on a timeline, studios, classes and members who still need a waiver" width="88%"></picture></p>

- Edit member records, plans and who can enter the building
- Issue memberships, and record payments made outside the site
- Publish approved policies and track training
- Look through bookings, reports and the staff change log
- Set permissions for each role and manage reader access

## Engineering highlights

### Doors and machines

- **Fail-closed readers.** Each tap goes through an Orange Pi gateway, which sends
  an HMAC-signed request to the API. If no valid response comes back within 1.8
  seconds, access is denied. Grants last at most 5 seconds, and replayed requests
  are rejected.
  ([gateway](firmware/arbor_reader/controller/wifi_controller.py), [API](backend/src/deviceAccess.ts), [firmware](firmware/arbor_reader/README.md))
- **Tested on a real reader.** Active members were let in, and expired or inactive
  members got a red light. When we stopped the gateway in the middle of a grant,
  the green light still went off when the grant expired.
  ([acceptance results](docs/NFC-ACCEPTANCE-2026-10-16.md))
- **Signed OTA updates.** Firmware updates are signed and delivered over Wi-Fi. If
  a new image fails within five minutes, the board rolls back to the previous one.
  A watchdog restarts stalled tasks.

### Data and security

- **No double bookings.** A PostgreSQL exclusion constraint blocks overlapping
  reservations, so the database catches them even if the app code misses one.
  ([migration](database/migrations/001_mvc.sql))
- **Revocable sessions.** Access tokens expire after 15 minutes and are kept only
  in memory. Refresh tokens rotate on every use, and reusing an old one revokes
  the whole session. ([authentication](docs/JWT-AUTH.md))
- **Role checks and audit log.** Roles are read from the database on every
  request, and every staff change is logged with its before and after values.
  ([role-based access](docs/rbac.md))

### Scale and operations

- **Load test at 10,000 members.** We ran one machine with 10,000 test members in
  the database and 150 simulated users active at once. It handled 23,062 requests
  in three minutes, and 2 of them failed. The member overview call behind the home
  page had a median response time of 10 ms, and every door decision was correct.
  CI runs a smaller version of the test on every push.
  ([load tests](docs/LOAD-TESTING.md))
- **Email outbox.** Requests write email to an outbox table and return without
  waiting for delivery. A background worker claims each message with a database
  lease and sends it through Brevo. ([email](docs/EMAIL-NOTIFICATIONS.md))
- **One-command deploy.** `npm run aws` creates the whole AWS environment as one
  CloudFormation stack, or updates it if it already exists.
  ([AWS guide](docs/AWS-DEPLOYMENT.md))
- **Automated tests.** More than 2,000 tests cover the API, the React app, the
  reader gateway and the firmware, and six GitHub Actions workflows run them. The
  report tests include the 25-hour day when New York's clocks fall back.

## OBSIDIAN reader board

<a href="hardware/obsidian/"><img src="docs/assets/obsidian-angled.webp" alt="3D render of the OBSIDIAN v0.5.5 board: black four-layer PCB with an NFC antenna etched into the left half, a row of ten LEDs along the top, a USB-C port, an ESP32-C3 module with its Wi-Fi antenna, and a bear logo in the corner"></a>

OBSIDIAN is ARBOR's own NFC reader: one assembled board in place of an ESP32
dev kit, an NFC module, LEDs and loose wiring. It runs the same reader firmware
and joins the same gateway. Designed in KiCad 10 by Maximus Regent.

| Part | Detail |
| --- | --- |
| Board | 4 layers, 74 × 47.2 mm, ENIG finish, black solder mask |
| Processor | ESP32-C3-MINI-1 with Wi-Fi |
| NFC | NXP PN7160, antenna etched into the board |
| Feedback | Ten WS2812B color LEDs and a buzzer |
| Power and I/O | USB-C for power and programming, Qwiic connector, RUN/SVC switch |
| Assembly | 132 parts, top side only |

The [order package](hardware/obsidian/v0.5.5-order-package/) has Gerbers, parts
and placement files for JLCPCB or any other assembler, plus renders and a STEP
model. The editable design is in [`hardware/obsidian/v0.5.5-design`](hardware/obsidian/v0.5.5-design/),
and the [hardware guide](docs/HARDWARE-GUIDE.md#10-obsidian-board) covers ordering
and setup.

## Architecture

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/architecture-dark.svg"><img src="docs/assets/architecture.svg" alt="Browsers reach CloudFront over HTTPS. CloudFront serves the React site from S3 and sends API calls through a load balancer to the Express API on EC2, which uses PostgreSQL on RDS, all in one CloudFormation stack on AWS. NFC readers, the OBSIDIAN board or an ESP32, send each tap over Wi-Fi to an Orange Pi gateway, which asks the site over signed HTTPS. The API sends email through Brevo and payments through Stripe in test mode."></picture>

<p><picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/react-19-dark.svg"><img src="docs/assets/badges/react-19.svg" alt="React 19" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/typescript-dark.svg"><img src="docs/assets/badges/typescript.svg" alt="TypeScript" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/vite-8-dark.svg"><img src="docs/assets/badges/vite-8.svg" alt="Vite 8" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/express-5-dark.svg"><img src="docs/assets/badges/express-5.svg" alt="Express 5" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/nodejs-24-dark.svg"><img src="docs/assets/badges/nodejs-24.svg" alt="Node.js 24" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/postgresql-16-dark.svg"><img src="docs/assets/badges/postgresql-16.svg" alt="PostgreSQL 16" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/aws-cloudformation-dark.svg"><img src="docs/assets/badges/aws-cloudformation.svg" alt="AWS CloudFormation" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/docker-compose-dark.svg"><img src="docs/assets/badges/docker-compose.svg" alt="Docker Compose" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/stripe-dark.svg"><img src="docs/assets/badges/stripe.svg" alt="Stripe" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/brevo-dark.svg"><img src="docs/assets/badges/brevo.svg" alt="Brevo" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/esp32-dark.svg"><img src="docs/assets/badges/esp32.svg" alt="ESP32" height="28"></picture> <picture><source media="(prefers-color-scheme: dark)" srcset="docs/assets/badges/kicad-10-dark.svg"><img src="docs/assets/badges/kicad-10.svg" alt="KiCad 10" height="28"></picture></p>

If AWS costs too much, there's also a [single-server setup](docs/SPONSOR-HANDOFF.md)
that runs on Docker Compose.

## Run the demo

Install Node.js 24 (24.22.1 or newer) and Docker (Docker Desktop, or Docker Engine
with Compose v2 on Linux). Start Docker, then run this from the repository root:

```sh
npm run dev
```

Open **http://localhost:5173** and choose **Member demo** or **Admin demo**. The
launcher installs dependencies and starts a separate PostgreSQL database with
sample data. To send real confirmation email, configure the
[email settings](docs/LOCAL-DEVELOPMENT.md) and run `npm run dev:email`.
`npm run verify` runs the full test suite.

> [!CAUTION]
> `compose.mvc.yml` has development-only database authentication and sample
> accounts. Never expose it as the live site. Use the
> [AWS setup](docs/AWS-DEPLOYMENT.md) or the [single-server files](docs/hosting/) instead.

## Documentation

### Start here

- [Get started](docs/GET-STARTED.md): set up, run and test, with instructions
  for AI coding agents ([AGENTS.md](AGENTS.md))
- [AWS deployment](docs/AWS-DEPLOYMENT.md): the studio's hosting, set up with
  `npm run aws` or by hand
- [Hardware guide](docs/HARDWARE-GUIDE.md): parts, wiring, firmware, the Orange Pi
  gateway and adding readers
- [Backend and server guide](docs/BACKEND-GUIDE.md): architecture, API, sign-in,
  configuration, testing and production
- [Source handoff](docs/SOURCE-HANDOFF.md): package contents, recovery, and what
  needs a code change to adjust

### Run the studio

- [Database overview](docs/SPONSOR-DATABASE-OVERVIEW.md): what ARBOR stores, how
  records are protected, backups and pre-launch checks
- [Single-server alternative](docs/SPONSOR-HANDOFF.md): ARBOR on one Ubuntu
  server, at lower cost
- [Team handoff](docs/TEAM-HANDOFF.md): membership and access workflows
- [Email notifications](docs/EMAIL-NOTIFICATIONS.md): sender, worker and
  notification setup

### Development

- [Local development](docs/LOCAL-DEVELOPMENT.md): demo accounts, email mode and
  troubleshooting
- [Code guide](docs/CODE-GUIDE.md): which module owns what, and the conventions to follow
- [Architecture](docs/MVC.md): MVC structure and integration points
- [Authentication](docs/JWT-AUTH.md): signing keys and session behavior
- [Role-based access](docs/rbac.md): staff roles and permission rules
- [Scheduling](docs/scheduling-pr26.md): reservation rules
- [Equipment payments](docs/equipment-payments.md) and
  [studio rentals](docs/studio-rentals.md): Stripe checkout
- [Load testing](docs/LOAD-TESTING.md): check-in bursts, deadlines and sustained
  access tests

### Test results

- [Requirements traceability](docs/REQUIREMENTS-TRACEABILITY.md)
- [Primary verification](docs/PRIMARY-VERIFICATION.md)
- [NFC acceptance results](docs/NFC-ACCEPTANCE-2026-10-16.md)
- [Performance follow-up](docs/performance-2026-10-30.md)

## For the studio

<details>
<summary><b>Before you invite members</b></summary>

Work through the [launch checklist](docs/AWS-DEPLOYMENT.md#16-before-launch).

| Area | Status | Details |
| --- | --- | --- |
| Card payments | **Test mode** | Live payments need `STRIPE_MODE=live`, and the AWS tools need a small change in `deploy/aws` to pass a live key. |
| Reader access | **Test on site** | Once a reader is set up, tap an allowed card and check the LEDs. |
| Email, DNS and recovery | **Per install** | Check that sign-up and password-reset emails arrive, point your domain's DNS at the site, and test restoring the data on your server. |
| Policies and prices | **Studio sign-off** | Review plans, prices and waivers before members see them. |

</details>

<details>
<summary><b>Working with the database</b></summary>

`ddl/collaboratory-db-create.sql` is the base schema. A new database starts from it
and then applies the migrations in `database/migrations/` in order. `npm run dev`,
the AWS server and the `Dockerfile` all do this.

> [!WARNING]
> The `ddl/` scripts **drop and recreate objects**, and the insert script loads
> synthetic data. Never run them on shared or production records. To install or
> restore, follow the [AWS guide](docs/AWS-DEPLOYMENT.md#7-the-studio-database)
> and its [backups and recovery](docs/AWS-DEPLOYMENT.md#12-backups-and-recovery)
> section, or the [single-server guide](docs/SPONSOR-HANDOFF.md).

</details>

---

<sub>Built by Team ARBOR for the RIT Senior Development Project.</sub>
