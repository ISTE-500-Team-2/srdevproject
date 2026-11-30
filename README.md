<p align="center"><img src="docs/assets/arbor-banner.svg" alt="ARBOR" width="100%"></p>

ARBOR is The Collaboratory's member site and staff workspace. Members see
their memberships, book equipment and sign waivers. Staff run the studio from a
workspace with per-role permissions, and every staff change is logged.

<p align="center"><a href="docs/AWS-DEPLOYMENT.md"><img src="docs/assets/route-studio.svg" alt="Run the studio" width="32%"></a> <a href="#run-the-demo"><img src="docs/assets/route-demo.svg" alt="Run the demo" width="32%"></a></p>

[Get Started](docs/GET-STARTED.md) shows how to set up, run and test ARBOR. We
recommend working with an AI coding agent; the project,
the [AWS setup](docs/AWS-DEPLOYMENT.md#2-set-up-with-an-ai-agent-recommended) and
[reader setup](docs/HARDWARE-GUIDE.md#setting-up-with-an-ai-agent) have
instructions written for agents ([AGENTS.md](AGENTS.md)).

The [AWS deployment guide](docs/AWS-DEPLOYMENT.md) sets up the studio's site.
Developers can [run the demo](#run-the-demo) in one command. Until December 12,
2026, team members reach the team's RIT site through
[RLES](docs/rles-team-quick-start.md).

## Run the demo

Install **Node.js 24.22.1+ (24.x)** and Docker (Docker Desktop, or Docker Engine
with Compose v2 on Linux), start Docker, then run this from the repository root:

```sh
npm run dev
```

Open **http://localhost:5173** and choose **Member demo** or **Admin demo**. The
launcher installs dependencies and starts an isolated sample PostgreSQL database.
To send real confirmation email, configure the
[documented settings](docs/LOCAL-DEVELOPMENT.md) and use `npm run dev:email`.

> [!CAUTION]
> `compose.mvc.yml` has development-only database authentication and sample
> accounts. Never expose it as the live site. Use the
> [AWS setup](docs/AWS-DEPLOYMENT.md) or the [single-server files](docs/hosting/) instead.

## What's in it

| For members | For the studio team |
| --- | --- |
| ![Member dashboard showing waivers, reservations, check-in status and membership access](docs/assets/readme-member-dashboard.png) | ![Staff workspace Today page showing machines on the floor, items that need attention and studios](docs/assets/readme-staff-today.png) |
| Register and confirm an email address | Manage members, plans and facility eligibility |
| Review memberships, day passes and payment records | Issue memberships and record external payments |
| Sign required waivers and review certifications | Publish approved policies and manage training |
| Reserve equipment, rooms and monthly studios, and enroll in classes | Review bookings, reports and staff change history |
| See access eligibility and check-in status | Manage role-based permissions and reader access records |

## Before you invite members

Work through the [launch checklist](docs/AWS-DEPLOYMENT.md#16-before-launch), including:

| Area | Status | What that means |
| --- | --- | --- |
| Card payments | **Off for the studio** | The server runs Stripe in test mode unless `STRIPE_MODE=live` is set; the AWS tools pass only a test key, so live payments on AWS need a small change to `deploy/aws` |
| Reader access | **Test on site** | Readers show allowed or refused on their LEDs or light bar. Once a reader is set up, tap an allowed card on it |
| Email, DNS and recovery | **Verify per install** | Confirm email delivery (sign-up and password reset depend on it), real DNS and a data restore on your server |
| Policies and prices | **Studio approval** | The studio reviews the starting plans, prices and waivers before members see them |

## How it fits together

```mermaid
flowchart LR
    Browser -->|HTTPS| CF[CloudFront]
    Pi[Orange Pi reader gateway] -->|HTTPS| CF
    CF -->|website| S3[(S3)]
    CF -->|/api| ALB[Load balancer] --> EC2[API on EC2] --> RDS[(RDS PostgreSQL)]
    EC2 --> Email[Brevo or SendGrid]
    EC2 --> Stripe
```

| Layer | Built with |
| --- | --- |
| Frontend | React 19, TypeScript, Vite 8; served from S3 through CloudFront |
| Backend | Express 5, Node.js 24, signed JWT authentication; on EC2 behind a load balancer |
| Data | PostgreSQL 16 on RDS, versioned migrations, audited staff changes, daily backups |
| Hosting | One CloudFormation stack ([deploy/aws](deploy/aws/)), set up and updated with `npm run aws` |
| Integrations | Brevo or SendGrid email, Stripe (test mode), NFC readers through an Orange Pi gateway |

The team's own site runs on a server at RIT ([RLES](docs/rles-team-quick-start.md)) until December 12, 2026. A single-server setup with Docker Compose is kept as a cheaper alternative
([single-server guide](docs/SPONSOR-HANDOFF.md)).

## Documentation

- [Get started](docs/GET-STARTED.md): set up, run, test (`npm run verify`), and instructions for AI agents
- [AWS deployment](docs/AWS-DEPLOYMENT.md): the studio's hosting (S3 and CloudFront, EC2 behind a load balancer, RDS, one CloudFormation stack), set up with `npm run aws` or by hand
- [Source handoff](docs/SOURCE-HANDOFF.md): package contents, setting up on AWS, recovery, fixed behaviour
- [Backend and server guide](docs/BACKEND-GUIDE.md): architecture, API, sign-in, configuration, testing, Stripe, PostgreSQL, production
- [Hardware guide](docs/HARDWARE-GUIDE.md): parts, wiring, firmware, Orange Pi gateway, adding readers
- [Database overview](docs/SPONSOR-DATABASE-OVERVIEW.md): what ARBOR stores, how records are protected, backups and pre-launch checks

<details open>
<summary><strong>Run the studio</strong></summary>

- [Single-server alternative](docs/SPONSOR-HANDOFF.md) runs ARBOR on one Ubuntu server
  instead, at lower cost.
- [Team handoff](docs/TEAM-HANDOFF.md) walks through membership and access workflows.
- [Email notifications](docs/EMAIL-NOTIFICATIONS.md) covers sender, worker and
  notification setup.

</details>

<details>
<summary><strong>Build on it</strong></summary>

- [Local development](docs/LOCAL-DEVELOPMENT.md): setup, demo accounts, email mode,
  troubleshooting
- [Architecture](docs/MVC.md): MVC structure and integration points
- [Load testing](docs/LOAD-TESTING.md): peak check-in bursts, validation deadlines,
  sustained access tests and CI performance checks
- [Authentication](docs/JWT-AUTH.md): JWT signing keys and session behavior
- [Email-only accounts](docs/email-only-accounts.md): registration, sign-in and
  password recovery
- [Equipment payments](docs/equipment-payments.md): Stripe test-mode checkout
  for equipment reservations
- [Role-based access](docs/rbac.md): staff roles and permission rules
- [Scheduling](docs/scheduling-pr26.md): reservation rules and upgrade compatibility
- [Studio rentals](docs/studio-rentals.md): monthly studios and Stripe test mode
- [Guided reader setup](docs/reader-guided-setup.md): USB setup of the development
  mini reader from the staff workspace

</details>

<details>
<summary><strong>The team's RIT site (until December 12, 2026)</strong></summary>

For the studio's site, see the [AWS deployment guide](docs/AWS-DEPLOYMENT.md).

- [RLES access guide](docs/rles-team-quick-start.md): connect as a team member
- [Automatic deployment](docs/AUTO-DEPLOYMENT.md): CI-gated deploys from `main`
- [Environment boundaries](docs/UNIFIED-ENVIRONMENT.md): read before looking up
  website accounts in SQL. The public site, NFC demo and legacy SQL connection use
  separate datasets.

</details>

<details>
<summary><strong>Test results</strong></summary>

- [Requirements traceability](docs/REQUIREMENTS-TRACEABILITY.md)
- [Primary verification](docs/PRIMARY-VERIFICATION.md)
- [NFC acceptance results](docs/NFC-ACCEPTANCE-2026-10-16.md)

</details>

## Working with the database

`ddl/collaboratory-db-create.sql` is the base schema. A new database starts from
it and then applies the migrations in `database/migrations/` in order; `npm run dev`
(`backend/src/scripts/init-demo.ts`), the AWS server (`deploy/aws/host/arbor`) and
the `Dockerfile` all use it. `ddl/collaboratory-insert.sql` is legacy sample data.

> [!WARNING]
> The `ddl/` scripts **drop and recreate objects**, and the insert script loads
> synthetic data. Never run them on shared or production records. To install
> or restore, follow the [AWS guide](docs/AWS-DEPLOYMENT.md#7-the-studio-database)
> and its [backups and recovery](docs/AWS-DEPLOYMENT.md#12-backups-and-recovery) section
> (or the [single-server guide](docs/SPONSOR-HANDOFF.md)).

## Maintaining the code

The [code guide](docs/CODE-GUIDE.md) says which module owns what, and the rules to
keep intact when you change it.

---

<sub>Built by Team ARBOR for the RIT Senior Development Project.</sub>
