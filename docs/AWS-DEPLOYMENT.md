# ARBOR on AWS

**For:** The Collaboratory's technical contact, and whoever runs ARBOR after the team  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Template:** [`deploy/aws/arbor.yaml`](../deploy/aws/arbor.yaml) (CloudFormation) · **Server tool:** [`deploy/aws/host/arbor`](../deploy/aws/host/arbor)

We designed ARBOR to run on AWS as one CloudFormation stack. During the project the site ran on a server at RIT to avoid cloud costs. This guide moves it to an AWS account the studio owns.

We recommend letting an AI coding agent do the setup ([§2](#2-set-up-with-an-ai-agent-recommended)). The manual steps are in §4–§10 if you'd rather do it by hand.

## Contents

1. [What gets built](#1-what-gets-built)
2. [Set up with an AI agent (recommended)](#2-set-up-with-an-ai-agent-recommended)
3. [Instructions for agents](#3-instructions-for-agents)
4. [Before you start](#4-before-you-start) (manual setup, §4–§10)
5. [First pass: network, database and build pipeline](#5-first-pass-network-database-and-build-pipeline)
6. [Build a release](#6-build-a-release)
7. [Choose the database: new or moved from the RIT server](#7-choose-the-database-new-or-moved-from-the-rit-server)
8. [Second pass: servers, load balancer and CloudFront](#8-second-pass-servers-load-balancer-and-cloudfront)
9. [Email, payments and readers](#9-email-payments-and-readers)
10. [First administrator](#10-first-administrator)
11. [Releasing updates](#11-releasing-updates)
12. [Backups and recovery](#12-backups-and-recovery)
13. [Day-to-day operation](#13-day-to-day-operation)
14. [Costs](#14-costs)
15. [Troubleshooting](#15-troubleshooting)
16. [Before launch](#16-before-launch)

## 1. What gets built

```mermaid
flowchart TB
    User[Browser] -->|HTTPS| CF[CloudFront]
    Reader[Orange Pi reader gateway] -->|HTTPS| CF
    Stripe -->|webhook| CF
    Email[Brevo or SendGrid] -->|webhook| CF
    CF -->|website files| S3[(S3 site bucket)]
    CF -->|/api/*| ALB[Application Load Balancer<br/>internal, private subnets]
    ALB --> EC2[EC2 app server<br/>Node/Express in Docker]
    EC2 --> RDS[(RDS PostgreSQL 16<br/>private subnets, encrypted)]
    EC2 --> SM[Secrets Manager]
    EC2 --> CW[CloudWatch Logs]
    EC2 -->|email| Email
    EC2 -->|payments| Stripe
```

| Part | What the stack creates |
|---|---|
| React frontend on S3 + CloudFront | Private S3 bucket served only through CloudFront (origin access control). CloudFront also forwards `/api/*` to the API, so the site and API share one address |
| Node.js/Express API on EC2 behind an Application Load Balancer | An Auto Scaling group keeping one Graviton EC2 server running (replaced automatically if it fails), behind an **internal** load balancer that only CloudFront can reach (CloudFront VPC origin) |
| PostgreSQL on RDS in a private subnet | RDS PostgreSQL 16, encrypted, in two private subnets with no internet route, reachable only from the app server, daily backups kept 14 days |
| VPC, security groups, HTTPS, encrypted storage | Own VPC; security groups allow only CloudFront → load balancer → app → database; HTTPS at CloudFront (TLS 1.2+); encrypted RDS, EBS, S3 and secrets; verified TLS from the app to the database |
| bcrypt + JWT | Unchanged in the app. The JWT signing key is generated into Secrets Manager |
| Stripe, email (Brevo or SendGrid), ESP32/NFC → Orange Pi gateway | Keys in Secrets Manager; webhooks and the gateway reach the API through CloudFront |

Also created: an ECR image repository, a CodeBuild project that builds each release from the source package, CloudWatch log groups, and (optional) email alarms.

No servers accept SSH. Administration is through **AWS Systems Manager Session Manager** in the browser: to open a shell on the app server (a *Session Manager shell* in this guide), go to **EC2 → Instances**, select the running `arbor-app` instance and choose **Connect → Session Manager → Connect**.

## 2. Set up with an AI agent (recommended)

Use an AI coding agent such as Claude Code, Codex or Cursor. The whole setup is one command, `npm run aws`, which we wrote for agents. Each step checks where things stand before acting, waits for AWS on its own, and is safe to rerun. When only a person can act, it stops with **NEEDS A PERSON** and says exactly what to do. Doing the same steps by hand in the AWS console ([§4–§10](#4-before-you-start)) takes an afternoon of careful work.

### What only a person can do

| When | What | Time |
|---|---|---|
| Before | Open the studio's AWS account on the paid plan, turn on two-step sign-in (MFA) for the account owner's login (the root user), and set a budget alert ([§4](#4-before-you-start)). Allow a day or two in case AWS has to unlock a new account | 20 min |
| Before | Give the agent limited access (below) | 10 min |
| Before | Answer the agent's setup questions: contact and sender addresses, the email service (Brevo or SendGrid), the web address, and whether to move the RIT records | 5 min |
| If moving the RIT records | A team member exports the database and the card key from the RIT server ([§7](#7-choose-the-database-new-or-moved-from-the-rit-server)) and hands both files over privately | 15 min |
| With your own domain | Add the DNS records the agent gives you at your domain provider (not needed when the domain's DNS is in Route 53) | 10 min |
| After the site is up | Open an email account (Brevo's free plan is enough) and verify the sender; open a Stripe account if you want to try test payments ([§9](#9-email-payments-and-readers)). To hand a key over, run `AWS_PROFILE=arbor-agent npm run aws -- secret BREVO_API_KEY` (`SENDGRID_API_KEY` if you chose SendGrid) yourself in a terminal in the package folder and paste it when asked (it isn't shown; in Windows PowerShell, first `$env:AWS_PROFILE='arbor-agent'`), or save it in a plain-text file with nothing else in it. Never paste keys into the chat. If you moved the RIT records, check the emails still waiting from RIT in a Session Manager shell before turning email on, and decide with the owner whether to cancel them (§7) | 30 min |
| After the site is up | Sign up on the site as the owner; the agent then makes that account the administrator. If you're moving the RIT records, the team makes your existing account an administrator on the RIT site before the export instead ([§10](#10-first-administrator)) | 5 min |
| With a fresh database | Add the studio's rooms in a Session Manager shell on the app server ([§1](#1-what-gets-built)), with the commands in [§7](#new-studio-database); the agent can't open a database shell. Until then rooms can't be booked or classes scheduled | 10 min |
| After the first deploy | If you gave an alert address, click **Confirm subscription** in the email from AWS Notifications within 48 hours; no alarms arrive until you do. If it was missed: **SNS → Subscriptions**, select the address → **Request confirmation**, or if it's gone, **SNS → Topics**, the `arbor-AlertTopic-…` topic → **Create subscription**, protocol **Email** | 1 min |
| Any time | Do any stack delete or backup restore yourself in the AWS console (the agent can't); delete the `arbor-agent` access key when setup is done; approve anything that deletes data, restores a backup, raises the monthly cost or replaces the card key | — |

### Give the agent limited access

Don't give the agent your own administrator sign-in. Before you start, unzip the source package (the files named below are inside it) and install the [AWS CLI v2](https://docs.aws.amazon.com/cli/latest/userguide/getting-started-install.html) on the computer the agent will use; step 3 needs it.

1. In the AWS console, first check the region at the top right: **US East (N. Virginia)** unless your account only allows another one ([§4](#4-before-you-start)). Create both stacks (`arbor-agent-access` and `arbor`) in this one region. A certificate for your own domain is the exception: it's always made in us-east-1 (§8). Then **CloudFormation → Create stack → With new resources**. Upload `deploy/aws/agent-access.yaml`, name the stack exactly `arbor-agent-access` (the tool looks for that name), leave its one parameter, **StackName**, as `arbor` (that's the name of the ARBOR stack it gives access to, not this stack's name), acknowledge that it creates IAM resources, and submit. It finishes in about a minute.
2. **IAM → Users → Create user** named `arbor-agent`, without console access. Choose **Attach policies directly** and pick **`arbor-agent`**.
3. Open the user → **Security credentials → Create access key → Command Line Interface**. On the computer the agent uses, run `aws configure --profile arbor-agent`, paste the key yourself, and give the same region as step 1 (for example `us-east-1`). The key stays in `~/.aws/credentials`, not in the chat.

With this access the agent can create and update the ARBOR stack, build releases, save integration keys and run the `arbor` server commands listed in [§13](#13-day-to-day-operation) (not a general shell). It can't delete the stack or the database, read the database password or the sign-in key, or change IAM, and it has no direct access to anything else in the account. The stack itself is built by a CloudFormation role that can manage servers, databases, networks and DNS anywhere in the account, so a changed template could reach other resources of those kinds: keep ARBOR in an AWS account that holds nothing else. It can read ARBOR's own integration keys (email, Stripe, gateway) and list the account's stacks, hosted zones and certificates. Every role the stack creates is capped, so even a changed template can't widen what the servers can do.

These limits catch mistakes, but they don't make the agent harmless: anyone who can deploy ARBOR can change what ARBOR does, so look over any change an agent proposes to `deploy/aws/` before it's deployed. If you'd rather give the agent administrator access, use a separate AWS account that holds only ARBOR (AWS Organizations), so nothing else is within reach.

When setup is done, delete the access key (**IAM → Users → arbor-agent → Security credentials**). Make a new one the next time you want the agent's help. That takes an administrator sign-in: the technical contact's own if the studio kept it, otherwise the owner makes a new one (§4). The monthly update, `status`, `server logs` and the reader move's gateway-key step all need a key.

Also keep `.local/aws/settings.json` from the agent's folder somewhere safe (it holds no secrets): it records the site's settings. Before the next update, from a new folder or another computer, copy it into `.local/aws/` there. If it's lost, `npm run aws -- settings` rebuilds it from the running site.

### Start the agent

On the agent's computer, you need the AWS CLI v2 (from the step above) and Node.js 24 (24.22.1 or a later 24.x release, from nodejs.org). Open the agent in the unzipped package folder, and paste:

> Set up ARBOR on AWS by following docs/AWS-DEPLOYMENT.md §3. Use the AWS profile arbor-agent. Ask me the setup questions first. Whenever the tool says NEEDS A PERSON, stop and tell me exactly what to do.

The tool finds the source package in the project folder or the folder above it (if your unzip program made an extra folder level, tell the agent where the zip is), and reads the agent-access values from AWS itself, so there's nothing to copy into the prompt.

The first setup takes 30 to 45 minutes, mostly waiting for AWS (measured November 28, 2026: 9 minutes for the first pass, 2 for the build, 16 for the second pass). A test run costs a few dollars. The agent can't delete a stack; it will tell you how to do that yourself.

## 3. Instructions for agents

This section is for AI agents setting up or running ARBOR on AWS. The rules in [GET-STARTED.md §7](GET-STARTED.md#7-instructions-for-agents) still apply. This section is the exception to "never connect to AWS", and applies only when the person asked you to set up or run the hosting.

### Before running anything

1. Confirm which AWS profile to use (normally `arbor-agent`) and run every command with it, for example `AWS_PROFILE=arbor-agent npm run aws -- settings` (in Windows PowerShell, first `$env:AWS_PROFILE='arbor-agent'`). Never ask for access keys in the chat. If it reports missing credentials, ask the person to set up the profile ([§2](#give-the-agent-limited-access)).
2. `npm run aws -- settings` creates `.local/aws/settings.json`. When the `arbor-agent-access` stack exists, it fills in `cloudFormationRoleArn` and `parameters.RolePermissionsBoundary` from it. If the `arbor` stack is already running, it copies the site's current settings instead of defaults; change only what the person asks for. An existing settings file is only checked, never refreshed: if someone changed the stack in the console since, move the file aside and run `settings` again before deploying. Fill in the rest with the person's answers; ask, don't invent addresses or domains. `StudioContactEmail`, `EmailFrom` and `EmailReplyTo` must all be real addresses before `EmailEnabled` is `true`.
3. `npm run aws -- check` shows the account, the stack's state and the next step.

### Set up and update

- `npm run aws -- deploy` does the first setup and every later update. It uses the newest `arbor-source-….zip` in the project folder or the folder above it; give a path after `deploy` if the package is elsewhere. Rerun it after each step the person finishes. The stack template, the code and the deploy steps all come from the package (the package's own copy of the tool does the deploy), so the folder you run it from can be an older version.
- Steps are slow: creating takes about 10 minutes, a build 2–5, the second pass 15–20, a release update about 10. Run the command in the background, save its output to a file, and wait for it to finish. If it's interrupted, run it again; it waits for anything still in progress.
- **Exit code 3** (`NEEDS A PERSON`): stop and pass the message on in plain words. Continue only after the person says it's done.
- When the person has already done a step ahead of time (for example, signed up as the owner), check rather than assume: `npm run aws -- status`, and the output of each `server` command.
- **Own domain with DNS in Route 53:** set `DomainName` and `HostedZoneId`. If the stack isn't in us-east-1, also request a certificate in us-east-1 as below and set `CertificateArn`.
- **Own domain with DNS outside Route 53:** the certificate must be in us-east-1. Request it with `aws acm request-certificate --region us-east-1 --validation-method DNS --domain-name arbor.yourstudio.com` (the studio's web address), read the validation record with `aws acm describe-certificate --region us-east-1`, passing the ARN the request printed as `--certificate-arn`, and give it to the person to add at their DNS provider. When `describe-certificate` shows `ISSUED`, set `parameters.DomainName` to the exact name requested (such as `arbor.yourstudio.com`) and `parameters.CertificateArn` to the ARN, then deploy. After the deploy, the person adds the CNAME the tool prints. On a site that's already running, have them add the CNAME to the existing `CloudFrontDomain` output before the deploy, and deploy in a quiet window: afterwards sign-in works only at the new address.
- **Exit code 1** (`FAILED`): read the reasons it printed and [§15](#15-troubleshooting). Fix only what's yours (settings, package), and don't retry the same thing more than once.

### Keys and member data

- Keys come from the person: either they run `AWS_PROFILE=arbor-agent npm run aws -- secret BREVO_API_KEY` in their own terminal and paste it at the hidden prompt, or they save it in a plain-text file and you run `npm run aws -- secret BREVO_API_KEY < file`. Never put a key on a command line, in the settings file, in the chat or in a commit. Offer to delete the key file afterwards.
- Moving the RIT records is decided before the first deploy, because a restore only loads into an empty database. Set `DatabaseSetup` to `restore`, `RestoreDumpKey` to `transfer/arbor-to-aws.dump` and `EmailEnabled` to `"false"` in the settings (check this especially when reusing the file from a test setup), then run `deploy`. The tool refuses a move with email on. It creates the stack, builds the release and stops twice, each with **NEEDS A PERSON**:
  1. For the dump ([§7](#7-choose-the-database-new-or-moved-from-the-rit-server)): once the person hands it over, `npm run aws -- upload-dump arbor-to-aws.dump`, then `deploy` again. The file holds member data: keep one copy in a private place until the real (not test) site is running and checked, because it can't be exported again once RIT's server is gone. Delete the other copies.
  2. For the card key: `npm run aws -- card-key < file`, then `deploy` again. The file holds the value after `ACCESS_CARD_HASH_KEY=` (the tool also accepts the whole line copied from the RIT env file).
- If a stack already made a new database, `deploy` refuses to switch to `restore`. The person deletes the stack ([§16](#removing-everything)) and you start again with `restore` set.

### Only with the person's explicit go-ahead

- Deleting anything. The tool can't, and the limited access doesn't allow it; the person deletes in the console.
- Setting `DeletionProtection` to `"false"`, or `card-key --replace-running` (it restarts the app so the new key takes effect). Restoring a backup ([§12](#12-backups-and-recovery)) is a console step for the person; the tool doesn't do it.
- Anything that raises the monthly cost: a bigger `InstanceType` or `DatabaseInstanceClass`, `DatabaseMultiAz`, or new AWS resources.
- Deploying changes to `deploy/aws/arbor.yaml` or `agent-access.yaml`. Show the person the change first.
- Live payments. This release accepts Stripe test keys only.

### Running the site

| Task | Command |
|---|---|
| State, release and health | `npm run aws -- status` |
| Recent app logs (errors, email, payments), from CloudWatch | `npm run aws -- server logs 200` |
| Restart after changing a key | `npm run aws -- server restart` (`secret` does this for you) |
| Manual database snapshot | `npm run aws -- server backup` |
| Make the first administrator | `npm run aws -- server promote-owner` with the owner's email address, for example `npm run aws -- server promote-owner owner@yourstudio.com` (after they sign up and confirm) |
| Release an update | Put the new package where the old one was, then `npm run aws -- deploy` (applies database changes after a snapshot) |
| Go back to the previous release | `npm run aws -- rollback` |

### Reporting back

Give the site address, the release tag, the commands you ran, and what the person still has to do. Don't say email works until the person has received a real sign-up email, or that payments work until a Stripe test payment shows up in Stripe.

## 4. Before you start

Sections 4–10 are the manual route. `npm run aws -- deploy` ([§2](#2-set-up-with-an-ai-agent-recommended)) runs the same steps; these sections are also the reference for what it does.

| You need | Notes |
|---|---|
| An AWS account owned by the studio | Sign up at aws.amazon.com with a credit or debit card and a phone, and choose the **paid plan**: the free plan closes the account after six months. Turn on MFA for the root user. For the console work, make an administrator sign-in for whoever does it: **IAM → Users → Create user**, allow console access, attach **AdministratorAccess**, turn on MFA, keep it while they look after the website (monthly updates, alarms, restores), and delete it when they stop. Don't use the root sign-in for setup |
| Region **us-east-1 (N. Virginia)** | Needed for an automatic certificate on your own domain. Other regions work with the CloudFront address or a certificate made separately in us-east-1. Some accounts only allow certain regions: AWS's multi-account sign-up and many company accounts lock them, and every other region then fails with "explicit deny in a service control policy". Use the region the console shows for that account |
| The source package | The `.zip` file from the team whose name starts with `arbor-source` (see [SOURCE-HANDOFF.md](SOURCE-HANDOFF.md)) |
| Optional: your own web address | A subdomain of the studio's website works well. Easiest if its DNS is in Route 53; otherwise you add two CNAME records (one to verify the certificate, one to point the address at CloudFront). Leave the verification record in place for good: AWS uses it to renew the certificate every year |
| A Brevo or SendGrid account | Sign-up confirmation email needs one ([section 9](#9-email-payments-and-readers)). Brevo's free plan is enough for the studio |
| Optional: Stripe test keys | Payments are test mode only in this release |

Set an AWS budget alert first (**Billing → Budgets**, for example $75 a month), so AWS warns you when spending passes that amount.

## 5. First pass: network, database and build pipeline

1. Open **CloudFormation → Create stack → With new resources**, upload `deploy/aws/arbor.yaml`.
2. Stack name: `arbor` (lowercase; it prefixes every resource).
3. Parameters:
   - **ImageTag:** leave blank.
   - **Studio settings:** your time zone, contact email and phone, and sender details. Use a typographic apostrophe (’), not a straight one ('), in names and addresses. Replace the default sender and reply-to addresses with the studio's own; someone at the studio has to be able to read that mailbox, because the email service sends its confirmation there. Keep **EmailEnabled** `false` for now.
   - **Sizing and safety:** **CloudFrontPrefixList** is required: in a second tab open **VPC → Managed prefix lists**, search for `com.amazonaws.global.cloudfront.origin-facing`, and copy its **Prefix list ID** (`pl-…`). It lets CloudFront's requests through to the load balancer. The other defaults are fine. Keep **DeletionProtection** `true`. Add an **AlertEmail** to receive alarms; AWS emails that address once, and no alarms arrive until someone clicks its confirmation link within 48 hours (if it was missed, see the §2 table, *After the first deploy*).
   - Web address fields can wait until the second pass.
4. Acknowledge that the stack creates IAM roles, then **Submit**.

About 10 minutes. **Outputs** then shows `SourceBucket`, `BuildProject`, `CardKeySecret` and `IntegrationsSecret`.

## 6. Build a release

If this package was built here before (for example after a rollback or a failed rollout), check **ECR → Repositories → arbor-app → Images** first: if its tag is listed, use it as **ImageTag** and skip the build, because a second build of the same tag fails.

1. On your computer, rename the source package to **`arbor-source.zip`**. In **S3**, open the `SourceBucket`, click **Create folder**, name it `source`, open it, and upload the renamed file. The build always reads `source/arbor-source.zip`.
2. In **CodeBuild**, open the `BuildProject` → **Start build**. It takes 2–5 minutes.
3. When it succeeds, the end of the build log shows:

   ```
   BUILT IMAGE TAG: handoff-01-ddd01988  (use it as the stack's ImageTag)
   ```

The build makes the server image (pushed to ECR) and uploads the website to the site bucket. It uses the exact versions pinned in the source.

## 7. Choose the database: new or moved from the RIT server

### New studio database

For a fresh database, set **DatabaseSetup** to `new` in the second pass. The empty database gets the ARBOR schema and starting catalog (plans, studios, equipment, a terms-of-service waiver, certifications, class templates, roles, and one building, `Collaboratory`). No sample accounts are created.

It has **no rooms**, and the website has no screen for adding them, so room booking and scheduling classes (which need a room) don't work until you add them. Get the list of rooms from the studio (name, where it is, how many people it holds), then, once the second pass (§8) has created the app server, in a Session Manager shell on it:

```sh
sudo arbor psql -c "INSERT INTO room (name, location, capacity) VALUES ('Training Room', 'Main floor', 18), ('Project Room A', 'North hallway', 6);"
sudo arbor psql -c "SELECT roomid, name, location, capacity, status FROM room ORDER BY name;"
```

Replace the two examples with the studio's rooms; each name must be different. To take a room out of use later: `sudo arbor psql -c "UPDATE room SET status = 'unavailable' WHERE name = 'Project Room A';"` (`'available'` puts it back). Machines, by contrast, are added in the staff workspace under **Equipment**.

Studios are a fixed list of eight (Harkonnen, Atreides, Corrine, Coruscant, Alderaan, Corellia, Paris, Big Apple). An administrator sets each one's rate and cancellation policy under **Studios**; one left unset isn't offered. To add, rename or retire one, ask the studio, then (sizes are `small`, `medium` or `large`):

```sh
sudo arbor psql -c "INSERT INTO app_studio (name, size) VALUES ('Studio 9', 'small');"
sudo arbor psql -c "UPDATE app_studio SET name = 'Paris Loft', revision = revision + 1 WHERE name = 'Paris';"
sudo arbor psql -c "UPDATE app_studio SET active = false, revision = revision + 1 WHERE name = 'Studio 9';"
```

A new studio then needs its rate and policy set under **Studios** like the others.

To correct a member's date of birth (the staff workspace can only add a missing one, and a wrong one switches the under-18 rules on or off), with the member's sign-in email and the right date:

```sh
sudo arbor psql -c "UPDATE \"user\" SET dob = DATE '1990-05-14', revision = revision + 1 WHERE lower(email) = lower('member@example.com');"
```

Check the member's sponsoring adult afterwards. Rooms come across with the moved RIT records.

### Moving the existing records from the RIT server

Anything changed on the RIT server after the dump is not moved, so the team stops all activity there (members, staff and readers) from the dump until the AWS site takes over. If the RIT site was used after a practice export, take a fresh one before access ends on December 12, 2026.

1. **On the RIT server**, a team member signs in and pauses releases first, so none can start during the export:

   ```sh
   touch /srv/arbor-full/auto-deploy/PAUSED
   ```

   For either export, they then wait for any release already in progress to finish and for `sudo cat /srv/arbor-full/auto-deploy/status.json` to show `"phase": "paused"` with a `lastCheck` time after they made the pause file (an interrupted release is put back first, which can switch the live container). For the final export only, they then note which app container serves the site (`sudo cat /srv/arbor-full/routing/active.json` shows its `publicPort`: 18082 for `arbor-email-app-green`, 28082 for `arbor-email-app-blue`, 8082 for `arbor-email-app`), and `docker stop` every public ARBOR app container that `docker ps` shows running (right after a release the previous one keeps running for a while). They leave `arbor-email-db` running, so nothing is written or emailed after the dump. Putting things back at RIT means starting the noted container again and removing the pause file. Then the dump, into a new private file (`umask 077`; if an earlier `~/arbor-to-aws.dump` is there, move it to private storage first):

   ```sh
   umask 077
   docker exec arbor-email-db pg_dump -U arbor_email -d arbor_email_dev -Fc --no-owner --no-privileges -n public > ~/arbor-to-aws.dump &&
     docker run --rm -i postgres:16.14-bookworm pg_restore --exit-on-error --file=/dev/null < ~/arbor-to-aws.dump &&
     echo dump OK
   ```

   After a practice export, remove the pause file (`rm /srv/arbor-full/auto-deploy/PAUSED`) so RIT's daily backups and releases carry on; leave it in place after the final export.

2. Copy it to your computer (`scp`), then upload it in S3 to the `SourceBucket` as **`transfer/arbor-to-aws.dump`**. Files under `transfer/` are deleted automatically after 30 days. The file contains member data: keep one copy in a private place until the real site is running and checked (it can't be exported again once RIT's server is gone), and delete the other copies.
3. **Copy the card key.** In Secrets Manager open the `CardKeySecret` (`arbor/access-card-hash-key`) → **Retrieve secret value → Edit**, and replace the generated value with the value of `ACCESS_CARD_HASH_KEY` from `/srv/arbor-full/arbor-email-app.env` on the RIT server (a team member copies it). Paste only what follows `=`, without quotes. Without it every enrolled card and reader stops working.
4. In the second pass set **DatabaseSetup** `restore` and **RestoreDumpKey** `transfer/arbor-to-aws.dump`.

The export copies the RIT site's whole database, test and demonstration accounts included; it doesn't pick records. If the studio wants some removed, the team and the studio agree which, and someone removes them on the AWS site before launch. Before the final export, the team cancels future test studio rentals on the RIT site, signed in as each renter: on AWS a rental on a staff account can only be cancelled by that account, and one paid with a Stripe test card can't be cancelled once Stripe is off. The copy also holds emails that were waiting to go out at RIT. Before turning email on, whoever runs the site checks them in a Session Manager shell on the app server: `sudo arbor psql -c "SELECT kind, count(*) FROM app_notification_outbox WHERE status = 'pending' GROUP BY kind;"`, and decides with the studio whether any should still go out. To see them one by one: `sudo arbor psql -c "SELECT id, kind, userid, COALESCE(worker_v2_due_at, due_at) AS send_at FROM app_notification_outbox WHERE status = 'pending' ORDER BY send_at, id;"`; to cancel only some, add `AND id IN (101, 102)` (the IDs you chose) to the cancel command below. To cancel all of them: `sudo arbor psql -c "UPDATE app_notification_outbox SET status = 'obsolete', counts_for_sla = false, updated_at = NOW() WHERE status = 'pending';"`. Try both in the rehearsal first. Whatever you decide for the rest, cancel the waiting account confirmations, email-change confirmations and password resets, because their links point to the RIT site: `sudo arbor psql -c "UPDATE app_notification_outbox SET status = 'obsolete', counts_for_sla = false, updated_at = NOW() WHERE status = 'pending' AND kind IN ('account_confirmation', 'email_change_confirmation', 'password_reset');"`. Members who were in the middle of one start it again on the new site.

Members keep their passwords. Everyone signs in again once, because the sign-in key is new.

## 8. Second pass: servers, load balancer and CloudFront

1. **CloudFormation → arbor → Update stack → Make a direct update → Use existing template.**
2. Set:
   - **ImageTag:** the tag from the build.
   - **DatabaseSetup / RestoreDumpKey:** from section 7.
   - **Web address (optional):**
     - Domain with DNS in Route 53 (stack in us-east-1): **DomainName** + **HostedZoneId** of the public hosted zone that already serves the domain. The certificate and DNS record are created for you.
     - Domain elsewhere: request a certificate for it in **ACM in us-east-1**, validate it with the CNAME ACM gives you, then set **DomainName** + **CertificateArn**. After the update, add a CNAME from your domain to the `CloudFrontDomain` output. On a site that's already running, add the CNAME first (the `CloudFrontDomain` output is already there) and do the update in a short quiet window: from the moment it finishes, sign-in works only at the new address.
     - No domain yet: leave all three blank and use the `xxxx.cloudfront.net` address. You can add a domain later; every site URL in Stripe, the email service's webhook and the Orange Pi gateway ([§9](#card-readers)) must then be updated. The old `cloudfront.net` address still opens the pages afterwards, but signing in, booking and every other change are refused there, so tell members and staff the new address and test a sign-in and a booking on the new **SiteUrl**. Links already emailed for a sign-up confirmation, an email change or a password reset still point to the old address, so members with one of those unfinished start it again at the new address.
3. Submit. 15–20 minutes: CloudFront takes the longest.

When the stack reaches `UPDATE_COMPLETE`, the server has set up the database, checked that every migration is applied, started the app and passed its health check. If any of that fails, CloudFormation rolls the update back on its own. **Outputs → SiteUrl** is your site.

## 9. Email, payments and readers

All keys go in the `IntegrationsSecret` (`arbor/integrations`): **Secrets Manager → Retrieve secret value → Edit**, fill only what you use (for a key that isn't listed, such as `BREVO_API_KEY` and `BREVO_WEBHOOK_TOKEN`, choose **Add row**), save. Then restart the app: **EC2 → Instances → arbor-app → Connect → Session Manager → Connect**, and run `sudo arbor restart`.

With the tool, save each key from a file and it restarts the app for you: `npm run aws -- secret BREVO_API_KEY < brevo-key.txt`.

| Key | Value |
|---|---|
| `BREVO_API_KEY` | Brevo API key (when **EmailProvider** is `brevo`) |
| `BREVO_WEBHOOK_TOKEN` | A random token of 32+ characters you make (`openssl rand -hex 32`); Brevo sends it with each delivery report |
| `SENDGRID_API_KEY` | SendGrid API key with only **Mail Send** permission (when **EmailProvider** is `sendgrid`) |
| `SENDGRID_WEBHOOK_PUBLIC_KEY` | SendGrid's signed-webhook verification key |
| `STRIPE_TEST_SECRET_KEY` | `sk_test_...` or `rk_test_...` (live keys are refused) |
| `STRIPE_STUDIO_WEBHOOK_SECRET` | `whsec_...` from the Stripe webhook endpoint |
| `ACCESS_SETUP_GATEWAYS_JSON` | A list with one entry per gateway: `id` (for example `orange-pi-01`), `name` and a random `secret` of 32 or more characters. On the Pi, `move_gateway.py gateway-key` writes it for you |

### Choose an email service (required for sign-up)

New members confirm their email address before they can sign in, so the site needs one of these. **EmailProvider** is `brevo` unless you change it to `sendgrid`.

| | Brevo | SendGrid |
|---|---|---|
| Cost | Free plan, 300 emails a day | Free 60-day trial (100 a day), then from about $20 a month |
| Used by | The RIT site since September | The team's original plan |
| Delivery reports | Webhook with a token you make | Signed webhook |

Check each service's current prices before choosing. The studio's volume (sign-up confirmations, password resets, reminders) fits comfortably in Brevo's free plan.

### Brevo

1. Sign up at brevo.com. Under **Senders, Domains & Dedicated IPs → Senders**, add the address in **EmailFrom** and confirm the email Brevo sends to it. For the studio's real launch, also authenticate the studio's domain there (**Domains**), so mail isn't marked as spam.
2. **Settings → Security → Authorized IPs → Deactivate blocking.** Brevo otherwise refuses requests from server addresses it hasn't seen, and the app server's address changes with every update. (Brevo notes this lowers the protection of a leaked key; keep the key only in AWS.)
3. **SMTP & API → API Keys → Generate a new API key.** Save it in a file and run `npm run aws -- secret BREVO_API_KEY < file` (in Windows PowerShell, run `npm run aws -- secret BREVO_API_KEY` and paste the key at the hidden prompt), or put it in `BREVO_API_KEY` by hand.
4. Make a token: `openssl rand -hex 32 > brevo-webhook-token.txt`, then `npm run aws -- secret BREVO_WEBHOOK_TOKEN < brevo-webhook-token.txt`. (In Windows PowerShell, which has neither `openssl` nor `< file`: make the token with `node -e "console.log(require('crypto').randomBytes(32).toString('hex'))"`, then run `npm run aws -- secret BREVO_WEBHOOK_TOKEN` and paste it at the hidden prompt. By hand, add any random value of 32 or more characters as `BREVO_WEBHOOK_TOKEN` in the `IntegrationsSecret`.)
5. **Transactional → Settings → Webhooks → Add a new webhook:** the URL is the site address (the stack's **SiteUrl** output) followed by `/api/webhooks/brevo`. Choose the events Delivered, Hard bounce, Soft bounce, Blocked, Spam, Invalid email and Unsubscribed. Under authentication choose **Bearer token** and paste the token from step 4. Don't put the token in the URL.
6. Set **EmailProvider** `brevo` and **EmailEnabled** `true` (the tool: in the settings, then `npm run aws -- deploy`; by hand: a stack update with all other parameters unchanged). The server is replaced with one that has email on; the site stays up.

To check, sign up with a real address. The confirmation should arrive, and Brevo's **Transactional → Logs** should show it as delivered.

### SendGrid

1. **Settings → Sender Authentication → Authenticate Your Domain** for the domain in **EmailFrom**, and add the DNS records it lists. (A single verified sender works for testing.)
2. **Settings → API Keys → Create** with **Restricted Access → Mail Send** only. Put it in `SENDGRID_API_KEY`.
3. **Settings → Mail Settings → Event Webhook:** the URL is the site address (the stack's **SiteUrl** output) followed by `/api/webhooks/sendgrid`; events Delivered, Bounced, Dropped, Spam Reports, Unsubscribes, Group Unsubscribes; turn on **Signed Event Webhook** and copy its verification key into `SENDGRID_WEBHOOK_PUBLIC_KEY`. Keep it the one line of text SendGrid shows (the `secret` command also turns a multi-line PEM key into that form; a line break typed into Secrets Manager by hand stops the app from starting).
4. Update the stack with **EmailProvider** `sendgrid` and **EmailEnabled** `true` (all other parameters unchanged). The server is replaced with one that has email on; the site stays up.

To check, sign up with a real address. The confirmation should arrive, and SendGrid's activity feed should show it as delivered.

### Stripe (test mode)

Only on a test site. On the studio's real site, leave both Stripe keys out: with test keys anyone could pay with a test card and get a real membership. Real payments are taken outside ARBOR and recorded by staff.

Switch Stripe to **Test mode**. Under **Developers → Webhooks → Add endpoint**, set the URL to the site address followed by `/api/webhooks/stripe-studios`, and select the events `checkout.session.completed`, `checkout.session.expired`, `checkout.session.async_payment_succeeded`, `checkout.session.async_payment_failed`, `customer.subscription.created`, `customer.subscription.updated`, `customer.subscription.deleted`, `invoice.paid`, `invoice.payment_failed`, `invoice.upcoming`, `refund.created`, `refund.updated` and `refund.failed`. The test key is the **Secret key** (`sk_test_…`) under **Developers → API keys**, not the publishable `pk_test_` key. Save the endpoint's signing secret as `STRIPE_STUDIO_WEBHOOK_SECRET` and the test key as `STRIPE_TEST_SECRET_KEY`. The app won't start with the key but no signing secret: by hand, add both to the `IntegrationsSecret` before running `sudo arbor restart`; with the tool, `npm run aws -- secret` waits to restart until both are saved. After §10, to test: set up a studio with a rate and an approved policy, have a test member with an active monthly membership book it, and pay with Stripe's test card `4242 4242 4242 4242` (any future date and any CVC). Stripe should show the payment and a successful webhook delivery, and ARBOR the booking as paid.

### Card readers

The Orange Pi gateway and the readers move with a tool: [HARDWARE-GUIDE.md, Moving the readers and gateway to the studio](HARDWARE-GUIDE.md#moving-the-readers-and-gateway-to-the-studio). In short, on the Pi `move_gateway.py gateway-key` makes the gateway's entry, you save it here with `AWS_PROFILE=arbor-agent npm run aws -- secret ACCESS_SETUP_GATEWAYS_JSON < gateway-entry.json` (in Windows PowerShell, paste its one line at the hidden prompt instead, as the hardware guide's step 3 explains), and `move_gateway.py apply`, with `--to` set to the stack's **SiteUrl**, points the gateway and every reader at this site. The mini reader also needs a new gateway name and certificate for the studio's network, which means a firmware rebuild and a USB flash (the guide covers it).

If records were moved from the RIT server with the old card key, existing readers and cards keep working once the Pi points here. With a fresh database, first create what the readers belong to: machines under **Equipment** in the staff workspace, rooms as in [§7](#new-studio-database) (the `Collaboratory` building is already there); then add each reader in the website (with its old ID and a reason), give the Pi its new secret with `move_gateway.py reader` (the hardware guide's step 4), finish the move, and only then enroll members' cards.

## 10. First administrator

1. Sign up on the site with the owner's email and confirm it.
2. Open a Session Manager shell on the app server and run:

   ```sh
   sudo arbor promote-owner owner@yourstudio.com
   ```

3. Sign out and back in. Give other staff roles from the staff workspace.

It refuses if the account isn't confirmed or an administrator already exists. After a move from the RIT server, the moved records already have the team's administrators: before the export, a team administrator gives the owner's existing account (or a new one) the administrator role on the RIT site; after the move, the owner signs in with it and switches off the team's accounts. If that didn't happen before the export, a team member signs in to the new site with their administrator account and gives the owner the role; arrange this before December 12, 2026, when the team loses access.

## 11. Releasing updates

A new release arrives as a new source package from whoever maintains the code ([SOURCE-HANDOFF.md](SOURCE-HANDOFF.md) explains how to make one with `scripts/package-source.sh`).

**With the tool (or an agent):** put the new package where the old one was and run `npm run aws -- deploy`. It builds the release, checks for database changes, takes a snapshot and applies them if there are any, then rolls the new release out. Note the running release first (`npm run aws -- status`); `npm run aws -- rollback` with that tag goes back to it, for example `npm run aws -- rollback handoff-01-1f55ffd3`. Without a tag it picks the release built before the current one, which may not be the one that was running. After a rollback, move the newer package out of both the project folder and the folder above it, and keep the older one (or always give the older package's path after `deploy`): `deploy` always installs the newest package it finds, including on the monthly patch run. Keep the previous package until a new release has proved itself.

**By hand:**

1. If the new package changes `deploy/aws/arbor.yaml`, first update the stack with **Replace existing template** (upload the new file), keeping every parameter as it is. The build uses the stack's own build steps, so this must come first. The tool does this for you.
2. Upload the new package as `source/arbor-source.zip`, start the build, and note the new tag from the end of its log.
3. **If the release adds migrations** (new files in `database/migrations/`), apply them first: in a Session Manager shell, run `sudo arbor migrate` with the new tag, for example `sudo arbor migrate handoff-01-1f55ffd3`. It takes an RDS snapshot, waits for it, then applies the migrations using the new release. The running site keeps working: migrations are written to work with the previous release.
4. **Update the stack** with the new **ImageTag**. A new server starts, and it replaces the old one only after it passes its checks. If you forgot step 3, the new server refuses to start, the update rolls back, and the old server keeps running.

**Rolling back an app release:** update the stack with the previous ImageTag. Leave migrations in place; the older release runs on the newer schema. Don't restore a database backup to undo an app release.

## 12. Backups and recovery

| What | How | Kept |
|---|---|---|
| Automatic RDS backups with point-in-time recovery | Daily, plus transaction logs | **BackupRetentionDays** (14) |
| Snapshot before every migration | `sudo arbor migrate` | Until deleted |
| Manual snapshot | `sudo arbor backup` | Until deleted |
| Final snapshot when the database is replaced or the stack deleted | CloudFormation `Snapshot` policy | Until deleted |
| Website files | Rebuilt from the source package; the S3 source bucket is versioned. Uploaded equipment photos are in the database, so its backups cover them | — |
| Secrets | Secrets Manager. Deleting the stack deletes them at once; copy the card key first ([§16](#removing-everything)) | — |

Copy snapshots to another region or account for disaster recovery (**RDS → Snapshots → Copy**), if the studio's recovery plan needs it. Another account can't use a snapshot encrypted with AWS's default key: first copy it using a customer-managed KMS key, share that copy and give the other account use of the key, then copy it there.

### Restore the database

On a live site, first announce a maintenance window and stop member activity, staff changes and card taps (for example, close the studio for the hour): the old database keeps taking bookings until the switch, and those are lost. Reopen once the restored records are checked.

1. **Pick or make a snapshot.** For point-in-time: **RDS → Databases**, the database named under **CloudFormation → arbor → Resources → Database** (`arbor-db`, or after an earlier restore `arbor-db-` and a snapshot name) **→ Actions → Restore to point in time**, launch it as a temporary instance, then **Take snapshot** of it and delete the temporary instance. To restore the same snapshot a second time, copy it to a new short name first; the stack only changes when the name changes. To restore an automatic backup (named `rds:…`), copy it first to a short name (**RDS → Snapshots → Actions → Copy snapshot**): the restored database is named after the snapshot, and long names can exceed AWS's 63-character limit.
2. **Turn off deletion protection first, in its own update:** **CloudFormation → arbor → Update stack → Make a direct update → Use existing template**, change only **DeletionProtection** to `false`, submit, and wait for `UPDATE_COMPLETE` (a minute or two). This has to be a separate update: protection set in the same update as the restore applies only to the new database, so CloudFormation can't delete the old one. It keeps running outside the stack, and you keep paying for it.
3. **Restore:** update again with **RestoreFromSnapshot** = the snapshot name and **EmailEnabled** `false`, everything else unchanged except storage: check the snapshot's **Allocated storage** under **RDS → Snapshots**, and if it's larger than **DatabaseStorageGiB** (the database grows itself when it fills up), set **DatabaseStorageGiB** to that size, because a restore can't be smaller than its snapshot (if the tool's settings file sets `DatabaseStorageGiB`, change it there too, or the next deploy puts it back). Email goes off because the snapshot holds the emails that were waiting at that moment, some of which went out afterwards. CloudFormation builds a new database from your snapshot, switches the server to it, then snapshots the old database and deletes it. About 20 minutes (measured November 28, 2026).
4. **Check the records**, review the emails waiting to go out with the two commands in [§7](#moving-the-existing-records-from-the-rit-server) (cancel any already sent or out of date), then update once more with **DeletionProtection** `true` and **EmailEnabled** back to what it was before the restore (`false` stays `false`). Leave **RestoreFromSnapshot** as it is: clearing it would replace the restored database with an empty one.
5. **Check nothing was left behind:** **RDS → Databases** should list only the restored database (`arbor-db-` and the snapshot's name, for example `arbor-db-arbor-manual-20261129-022319`). If the stack's **Events** say "One or more resources could not be deleted" and the old `arbor-db` is still there, open it → **Modify** → uncheck **Enable deletion protection** → **Apply immediately**, then **Actions → Delete** (keep a final snapshot if you aren't sure).

Anything written after the chosen snapshot is lost. A snapshot from before a release that changed the database won't start with the newer release: restore it with the release that was running when it was taken (its **ImageTag**, which `npm run aws -- status` shows; note it when you take a manual backup), then update as in §11. That release's image must still be in ECR, which keeps the 30 newest; if it's gone, build it again from that release's source package (§6) before restoring. Keep the source package of every release whose backups you keep. The snapshot CloudFormation takes of the old database, and your manual ones, are kept until you delete them under **RDS → Snapshots**.

## 13. Day-to-day operation

From a Session Manager shell on the app server, or from your computer with `npm run aws -- server` followed by the command (all except `psql`). To use the computer commands after a manual setup, install Node.js and the AWS CLI v2, set up the `arbor-agent` profile as in §2 in the stack's region, and run `AWS_PROFILE=arbor-agent npm run aws -- settings` from the unzipped package folder first.

| Command | Does |
|---|---|
| `sudo arbor status` | Service state, health check, running release |
| `sudo arbor logs 200` | The service's start and stop messages. For the app's own output (errors, email, payments), use `npm run aws -- server logs` from your computer, or CloudWatch |
| `sudo arbor restart` | Re-reads secrets and restarts the app |
| `sudo arbor backup` | Manual database snapshot |
| `sudo arbor migrate handoff-01-1f55ffd3` | Snapshot, then apply that release's migrations |
| `sudo arbor promote-owner owner@yourstudio.com` | First administrator |
| `sudo arbor psql` | Database shell (careful). Type a query and press Enter; `\q` leaves |

- **Logs:** CloudWatch → Log groups → `/arbor/arbor/app` (kept 30 days) and `/arbor/arbor/build`.
- **Alarms** (with **AlertEmail**): no healthy app server for 5 minutes, more than 20 server errors in 5 minutes, database CPU over 80% for 15 minutes, database under 2 GB free.
- **Patching:** RDS applies minor PostgreSQL updates in the Sunday maintenance window. Every stack update re-reads the latest Amazon Linux 2023 image; when a newer one exists, the app server is replaced with a patched one (rolling, the site stays up). Run a stack update with unchanged parameters once a month (with the tool: `npm run aws -- deploy` with the same package). This patches the server's operating system only: the app's own software (Node.js and the packages built into the release) stays as it was built, and updating that needs a new release from a developer.
- **Scaling:** one server is expected to be enough. The load test (500 members, 45,000 requests, no errors) ran on a 16-core computer, not on the AWS server. Sign-in rate limits are tracked per server, so don't add servers without also adding a shared rate-limit store.

## 14. Costs

Approximate monthly cost in us-east-1 at on-demand prices, with light traffic. Check the [AWS Pricing Calculator](https://calculator.aws/) before committing.

| Item | Approx. per month |
|---|---|
| EC2 t4g.small + 20 GB disk + public IPv4 | $18 |
| Application Load Balancer | $18 |
| RDS db.t4g.micro, 20 GB, single zone | $14 |
| CloudFront, S3, ECR, Secrets Manager, CloudWatch | $5 |
| **Total** | **about $55** |

Optional extras: Multi-AZ database (**DatabaseMultiAz**) about +$14; Route 53 hosted zone $0.50; each build a few cents. Snapshots taken before updates, by hand or when the stack is removed are billed by size (about $0.10 per GB a month for the 20 GB database) until you delete them. The design avoids a NAT gateway (about $33/month) by giving the app server a public address with no open inbound ports.

**The database version has an end date.** AWS supports PostgreSQL 16 on RDS until February 28, 2029. After that it keeps running, but AWS adds Extended Support charges automatically, at about $0.10 per vCPU-hour in the first years (about $146 a month for the default 2-vCPU database, twice that with the standby copy). Before then, have a developer move the template to a newer PostgreSQL version and test the upgrade on a copy.

## 15. Troubleshooting

| Symptom | Check |
|---|---|
| "explicit deny in a service control policy" | The account's organization blocks that region (or service). Switch the console to a region the account allows, and set `region` in `.local/aws/settings.json` to the same one. The `arbor-agent-access` stack must be in that region too |
| `settings` didn't fill in `cloudFormationRoleArn` | The `arbor-agent-access` stack is in a different region from the AWS profile. Fix the profile's region (`aws configure --profile arbor-agent`), delete `.local/aws/settings.json` and run `settings` again |
| Update fails with "Received FAILURE signal" | The **Events** tab shows the end of the new server's setup log as the reason. For the full log, retry and connect to the new server while it runs: `sudo cat /var/log/arbor-bootstrap.log` |
| "the database is unreachable ... or this release has migrations that are not applied yet" | `npm run aws -- deploy` applies them for you. By hand: on the current server, run `sudo arbor migrate` with the new tag, then update the stack again. On the very first rollout there's no running server to do this on: read the setup error in **Events**, fix the package or the records file, and try the corrected move on a fresh test stack before the real one |
| `deploy` stops with "a restore only loads into an empty one" | The stack already made a new database. If it's a test setup with nothing you need, delete the stack ([§16](#removing-everything)) and deploy again with `DatabaseSetup` `restore` set from the start. If the site already holds records you need, don't delete anything: set `DatabaseSetup` back to `new` and plan the move with whoever maintains ARBOR |
| The site loads, but sign-in and every page with data fail; `/api/health` gives a 504 from CloudFront after 30 seconds | CloudFront can't reach the load balancer. Check that the stack's **CloudFrontPrefixList** is the `com.amazonaws.global.cloudfront.origin-facing` list of the stack's region (**VPC → Managed prefix lists**). |
| An update finishes with "Update successful. One or more resources could not be deleted" | A replaced database was still deletion-protected (§12 step 2 was skipped). It keeps running outside the stack. Delete it by hand as in §12 step 5 |
| A failed first setup leaves the stack in `ROLLBACK_COMPLETE` or `ROLLBACK_FAILED`, which can't be updated | Delete it ([§16](#removing-everything)); if the database blocks the delete, open it under **RDS → Databases → Modify**, uncheck **Enable deletion protection**, **Apply immediately**, then delete the stack again. Then fix the cause and run `deploy` again |
| A new account's first build or CloudFront distribution is refused (for example "Cannot have more than 0 builds in queue", or the account must be verified) | New AWS accounts start with some limits at zero. Open **Support → Create case → Account and billing** and ask for the limit to be lifted (free; usually a day or two), then run `deploy` again |
| The stack shows `UPDATE_ROLLBACK_FAILED` | An update failed and so did undoing it; the site may still be running, so don't delete anything. Open the stack's **Events**, fix the resource named in the last failure, then **Stack actions → Continue update rollback**. When it reaches `UPDATE_ROLLBACK_COMPLETE`, run `deploy` again |
| Site shows the old version after an update | CloudFront caches pages for a few seconds; hard-refresh. Check the ImageTag in the stack parameters |
| Sign-up email never arrives | `EmailEnabled` true and **EmailProvider** the service you set up? Its key (`BREVO_API_KEY` or `SENDGRID_API_KEY`) saved? Sender verified there? `npm run aws -- server logs 200` for "provider refused" |
| Brevo webhook 401 | The Bearer token in Brevo doesn't match `BREVO_WEBHOOK_TOKEN` |
| The site goes down right after a key was saved (the restart reports an error, or the "no healthy app server" alarm arrives) | The app won't start with a malformed key. The tool checks most keys before saving them, but not values edited by hand in **Secrets Manager**. `npm run aws -- server logs 50` names the key; save the right value again. To switch an integration off instead: for email, first set **EmailEnabled** `false` in a stack update, then clear the provider's key; for Stripe, clear `STRIPE_TEST_SECRET_KEY` first, then `STRIPE_STUDIO_WEBHOOK_SECRET`. The server retries every few seconds and picks it up; then `npm run aws -- status`. If the tool printed *Saved* and then said there's no healthy app server, the new value is already saved: wait a few minutes for the app to retry or for AWS to start a replacement server, then check `status` again; if it stays down, look at the app logs and the stack's **Events** |
| SendGrid webhook 401 | Verification key in `SENDGRID_WEBHOOK_PUBLIC_KEY` doesn't match the one SendGrid shows |
| Stripe webhook 400 `INVALID_SIGNATURE` | `whsec_` from a different endpoint |
| Readers stopped after the move | Card key not copied (section 7), or the Pi still points at the RIT server |
| CodeBuild fails at `VERSION.txt is missing` | Upload a package made by `scripts/package-source.sh`, not a GitHub download |

More app-level troubleshooting: [BACKEND-GUIDE.md §15](BACKEND-GUIDE.md#15-troubleshooting).

## 16. Before launch

On November 28, 2026 we ran the whole setup in a real AWS account, using an agent with the limited access in §2, in US East (Ohio): first setup, a release update, a backup restore, a rollback, signed reader and gateway messages from the Orange Pi, and removing everything. The problems that run turned up are fixed in this version. Not tried there: email delivery (no email account was connected; sign-up was confirmed through the database), Stripe, a custom domain, alarm emails, loading the RIT records into the AWS database (tested only against a stand-in database), and the `sudo arbor` commands in a Session Manager shell (the test used the tool). If you're keeping the records, rehearse the move with a practice export before December 12, 2026, with **EmailEnabled** `false`. Before the studio's real launch:

1. Do one complete test setup, with an agent or by hand, using the CloudFront address or a test domain, and a fresh database with test addresses the studio controls. If you also rehearse loading the RIT records, keep **EmailEnabled** `false` on that copy: it holds real members' addresses and emails that were waiting to go out. Its members' passwords also work and the site is on the internet, so get the owner's approval first, keep it separate from the email test, don't share its address, check the records the same day, and delete it as soon as you're done, including its final, manual and pre-update snapshots (below).
2. Sign up with a real email address and confirm the email arrives. If you want to try payments, make one Stripe test payment here, on the test site. Leave the Stripe keys off the real site: with test keys anyone could "pay" with a test card and get a real membership. Real payments are taken outside ARBOR and recorded at the front desk.
3. Take a backup and practice restoring it ([§12](#12-backups-and-recovery)); note who did it, when, and what was checked.
4. Delete the test stack (below), then set up the real one. If you reuse the settings file, set `EmailEnabled` back to `"false"` before moving the RIT records, and update the web address and any other final settings.
5. **On the real site,** before inviting members: save a copy of the card key (**Secrets Manager →** `arbor/access-card-hash-key` **→ Retrieve secret value**) in the studio's private recovery files, apart from the database backups (no backup or snapshot includes it); check the owner can sign in; if you moved the RIT records, review and cancel the emails still waiting from RIT (§7) before setting **EmailEnabled** `true`; try a new sign-up through the final address, confirm the new alarm subscription, leave Stripe keys out, and check the moved records (member counts, memberships, recent payments). The uploaded copy of the RIT database under `transfer/` in the `SourceBucket` deletes itself after about 30 days; to remove it sooner, an administrator opens the bucket in S3, turns on **Show versions**, and deletes every version of `transfer/arbor-to-aws.dump` (leave `source/` alone). Then delete the spare private copies of the records file, the `arbor-agent` access key (§2; after the reader move if that comes next) and any administrator sign-in the studio isn't keeping for its technical contact.

### Removing everything

Deleting a stack is permanent and only a person with administrator access can do it; the agent's limited access can't. In this order:

1. **Keep what you need.** Deleting the stack deletes its secrets **immediately** (no recovery window), including the **card key**: without it, cards and readers enrolled on this site can't be used anywhere else. Copy it first if you might need it (**Secrets Manager → arbor/access-card-hash-key → Retrieve secret value**). The database gets a final snapshot automatically. If this is the test run before the real site and you moved the RIT records, also keep the records file and the card key file until the real site is running and checked; the real site needs its own email key and webhook token too.
2. **Turn off deletion protection:** **CloudFormation → arbor → Update stack → Make a direct update → Use existing template**, set **DeletionProtection** `false`, submit, wait for `UPDATE_COMPLETE`.
3. **Empty both buckets:** in **S3**, select `arbor-sitebucket-…` → **Empty**, confirm; then the same for `arbor-sourcebucket-…` (it keeps old versions of each file, and **Empty** removes those too). CloudFormation can't delete a bucket that still holds anything.
4. **Delete the stack:** **CloudFormation → arbor → Delete**. About 15 minutes. If it ends in `DELETE_FAILED`, the **Events** tab names what's left; fix that (usually step 3) and delete again.
5. **Delete the snapshots** you no longer need under **RDS → Snapshots**: the final one (`arbor-snapshot-database-…`), manual ones (`arbor-manual-…`) and pre-update ones (`arbor-pre-migrate-…`), plus the snapshot CloudFormation made of the replaced database during a practice restore. Each is billed monthly while it's kept.
6. **Remove the agent's access** (if you made it, and you're not setting up the real site next with the same access): **IAM → Users → arbor-agent → Security credentials** → delete its access keys; **Permissions** → remove the `arbor-agent` policy; delete the user. Then **CloudFormation → arbor-agent-access → Delete** (it must come after the `arbor` stack, which uses its role).
7. **Clean up outside AWS:** remove what was made only for this setup: its CNAME records at your DNS provider, its Brevo or SendGrid webhook and its Stripe endpoint. When removing a test setup before the real one, keep shared records such as the email domain's authentication (DKIM, SPF) and anything the real site uses. If you copied snapshots to another region or account, delete those too.
8. **Check** the next day under **Billing → Bills** that no ARBOR charges continue. A certificate you made by hand in ACM can stay (it's free) or be deleted.

### Bringing a removed site back

If the real stack was deleted (by mistake, or to stop the costs) and you kept the final snapshot (`arbor-snapshot-database-…`) and a copy of the card key:

1. If `arbor-agent-access` was removed too, create it, the `arbor-agent` user and the profile again (§2). Move the old settings file aside, run `AWS_PROFILE=arbor-agent npm run aws -- settings`, and copy your previous site choices into the new file, keeping its new role and boundary values. Then set ARBOR up again as a new site (§2, or §5–§8) with **DatabaseSetup** `new` and **EmailEnabled** `false`, using the source package of the release that was running.
2. Restore the final snapshot over it as in [§12](#restore-the-database).
3. Put the saved card key back: `AWS_PROFILE=arbor-agent npm run aws -- card-key --replace-running < card-key.txt` (by hand: edit `arbor/access-card-hash-key` in Secrets Manager, then `sudo arbor restart`).
4. Save the email and gateway keys again (§9), review the waiting emails (§7) before turning email on, and unless you use your own domain, update the site address in the email webhook and on the gateway (the AWS address changes). Everyone signs in again once.

This combines steps that are each documented above; the whole sequence hasn't been run end to end.
