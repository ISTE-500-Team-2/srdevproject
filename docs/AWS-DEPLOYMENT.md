# ARBOR on AWS

**For:** The Collaboratory's technical contact, and whoever runs ARBOR after the team  
**Prepared by:** Team ARBOR · RIT Senior Development Project  
**Template:** [`deploy/aws/arbor.yaml`](../deploy/aws/arbor.yaml) (CloudFormation) · **Server tool:** [`deploy/aws/host/arbor`](../deploy/aws/host/arbor)

This is the team's original AWS plan (Jira SDTA-211), built as one CloudFormation stack. During the project the site ran on RIT's RLES servers to avoid cloud costs; this guide moves it to an AWS account the studio owns.

## Contents

1. [What gets built](#1-what-gets-built)
2. [Before you start](#2-before-you-start)
3. [First pass: network, database and build pipeline](#3-first-pass-network-database-and-build-pipeline)
4. [Build a release](#4-build-a-release)
5. [Choose the database: new or moved from RLES](#5-choose-the-database-new-or-moved-from-rles)
6. [Second pass: servers, load balancer and CloudFront](#6-second-pass-servers-load-balancer-and-cloudfront)
7. [Email, payments and readers](#7-email-payments-and-readers)
8. [First administrator](#8-first-administrator)
9. [Releasing updates](#9-releasing-updates)
10. [Backups and recovery](#10-backups-and-recovery)
11. [Day-to-day operation](#11-day-to-day-operation)
12. [Costs](#12-costs)
13. [Troubleshooting](#13-troubleshooting)
14. [What has been tested](#14-what-has-been-tested)

## 1. What gets built

```mermaid
flowchart TB
    User[Browser] -->|HTTPS| CF[CloudFront]
    Reader[Orange Pi reader gateway] -->|HTTPS| CF
    Stripe -->|webhook| CF
    SendGrid -->|webhook| CF
    CF -->|website files| S3[(S3 site bucket)]
    CF -->|/api/*| ALB[Application Load Balancer<br/>internal, private subnets]
    ALB --> EC2[EC2 app server<br/>Node/Express in Docker]
    EC2 --> RDS[(RDS PostgreSQL 16<br/>private subnets, encrypted)]
    EC2 --> SM[Secrets Manager]
    EC2 --> CW[CloudWatch Logs]
    EC2 -->|email| SendGrid
    EC2 -->|payments| Stripe
```

| Original plan | What the stack creates |
|---|---|
| React frontend on S3 + CloudFront | Private S3 bucket served only through CloudFront (origin access control). CloudFront also forwards `/api/*` to the API, so the site and API share one address |
| Node.js/Express API on EC2 behind an Application Load Balancer | An Auto Scaling group keeping one Graviton EC2 server running (replaced automatically if it fails), behind an **internal** load balancer that only CloudFront can reach (CloudFront VPC origin) |
| PostgreSQL on RDS in a private subnet | RDS PostgreSQL 16, encrypted, in two private subnets with no internet route, reachable only from the app server, daily backups kept 14 days |
| VPC, security groups, HTTPS, encrypted storage | Own VPC; security groups allow only CloudFront → load balancer → app → database; HTTPS at CloudFront (TLS 1.2+); encrypted RDS, EBS, S3 and secrets; verified TLS from the app to the database |
| bcrypt + JWT | Unchanged in the app. The JWT signing key is generated into Secrets Manager |
| Stripe, SendGrid, ESP32/NFC → Orange Pi gateway | Keys in Secrets Manager; webhooks and the gateway reach the API through CloudFront |

Also created: an ECR image repository, a CodeBuild project that builds each release from the source package, CloudWatch log groups, and (optional) email alarms.

No servers accept SSH. Administration is through **AWS Systems Manager Session Manager** in the browser.

## 2. Before you start

| You need | Notes |
|---|---|
| An AWS account owned by the studio | Root user with MFA; do the work as an IAM user or IAM Identity Center user with administrator access |
| Region **us-east-1 (N. Virginia)** | Needed for an automatic certificate on your own domain. Other regions work with the CloudFront address or a certificate made separately in us-east-1 |
| The source package | `arbor-source-<label>-<commit>.zip` from the team (see [SOURCE-HANDOFF.md](SOURCE-HANDOFF.md)) |
| Optional: a domain | E.g. `members.yourstudio.com`. Easiest if its DNS is in Route 53; otherwise you add one CNAME record |
| A SendGrid account | Sign-up confirmation email needs it ([section 7](#7-email-payments-and-readers)) |
| Optional: Stripe test keys | Payments are test mode only in this release |

Set an AWS budget alert first (**Billing → Budgets**, e.g. $75/month) so surprises show up early.

## 3. First pass: network, database and build pipeline

1. Open **CloudFormation → Create stack → With new resources**, upload `deploy/aws/arbor.yaml`.
2. Stack name: `arbor` (lowercase; it prefixes every resource).
3. Parameters:
   - **ImageTag:** leave blank.
   - **Studio settings:** your time zone, contact email/phone, sender details. Keep **EmailEnabled** `false` for now.
   - **Sizing and safety:** defaults are fine. Keep **DeletionProtection** `true`. Add an **AlertEmail** to receive alarms.
   - Web address fields can wait until the second pass.
4. Acknowledge that the stack creates IAM roles, then **Submit**.

About 15 minutes. **Outputs** then shows `SourceBucket`, `BuildProject`, `CardKeySecret` and `IntegrationsSecret`.

## 4. Build a release

1. In **S3**, open the `SourceBucket`. Upload the source package as **`source/arbor-source.zip`** (rename it; the build always reads that key).
2. In **CodeBuild**, open the `BuildProject` → **Start build**. It takes 10–15 minutes.
3. When it succeeds, the end of the build log shows:

   ```
   BUILT IMAGE TAG: handoff-01-ddd01988  (use it as the stack's ImageTag)
   ```

The build makes the server image (pushed to ECR) and uploads the website to the site bucket. It uses the exact versions pinned in the source.

## 5. Choose the database: new or moved from RLES

### New studio database

Nothing to do. In the second pass set **DatabaseSetup** `new`: the empty database gets the ARBOR schema and starting catalog (plans, studios, equipment, waiver, roles). No sample accounts are created.

### Moving the existing records from RLES

Do this in a quiet period; anything changed on RLES after the dump is not moved.

1. **On the RLES server** (`ssh -J serveo.net student@r9382`), pause releases and take the dump:

   ```sh
   touch /srv/arbor-full/auto-deploy/PAUSED
   docker exec arbor-email-db sh -c 'pg_dump -U "$POSTGRES_USER" -d arbor_email_dev -Fc --no-owner --no-privileges -n public' > ~/arbor-to-aws.dump
   docker run --rm -i postgres:16.14-bookworm pg_restore --list < ~/arbor-to-aws.dump > /dev/null && echo dump OK
   ```

2. Copy it to your computer (`scp`), then upload it in S3 to the `SourceBucket` as **`transfer/arbor-to-aws.dump`**. Files under `transfer/` are deleted automatically after 30 days. Delete your local copies after the move; the file contains member data.
3. **Copy the card key.** In Secrets Manager open the `CardKeySecret` (`arbor/access-card-hash-key`) → **Retrieve secret value → Edit**, and replace the generated value with `ACCESS_CARD_HASH_KEY` from `/srv/arbor-full/arbor-email-app.env` on RLES. Without it every enrolled card and reader stops working.
4. In the second pass set **DatabaseSetup** `restore` and **RestoreDumpKey** `transfer/arbor-to-aws.dump`.

Members keep their passwords. Everyone signs in again once, because the sign-in key is new.

## 6. Second pass: servers, load balancer and CloudFront

1. **CloudFormation → arbor → Update → Use current template.**
2. Set:
   - **ImageTag:** the tag from the build.
   - **DatabaseSetup / RestoreDumpKey:** from section 5.
   - **Web address (optional):**
     - Domain with DNS in Route 53 (stack in us-east-1): **DomainName** + **HostedZoneId**. The certificate and DNS record are created for you.
     - Domain elsewhere: request a certificate for it in **ACM in us-east-1**, validate it with the CNAME ACM gives you, then set **DomainName** + **CertificateArn**. After the update, add a CNAME from your domain to the `CloudFrontDomain` output.
     - No domain yet: leave all three blank and use the `xxxx.cloudfront.net` address. You can add a domain later; every site URL in Stripe and SendGrid must then be updated.
3. Submit. 20–30 minutes: CloudFront takes the longest.

When the stack reaches `UPDATE_COMPLETE`, the server has set up the database, checked that every migration is applied, started the app and passed its health check. If any of that fails, CloudFormation rolls the update back on its own. **Outputs → SiteUrl** is your site.

## 7. Email, payments and readers

All keys go in the `IntegrationsSecret` (`arbor/integrations`): **Secrets Manager → Retrieve secret value → Edit**, fill only what you use, save. Then restart the app: **EC2 → Instances → arbor-app → Connect → Session Manager → Connect**, and run `sudo arbor restart`.

| Key | Value |
|---|---|
| `SENDGRID_API_KEY` | SendGrid API key with only **Mail Send** permission |
| `SENDGRID_WEBHOOK_PUBLIC_KEY` | SendGrid's signed-webhook verification key |
| `STRIPE_TEST_SECRET_KEY` | `sk_test_...` or `rk_test_...` (live keys are refused) |
| `STRIPE_STUDIO_WEBHOOK_SECRET` | `whsec_...` from the Stripe webhook endpoint |
| `ACCESS_SETUP_GATEWAYS_JSON` | `[{"id":"orange-pi-01","name":"Front desk Pi","secret":"<32+ random characters>"}]` |

### SendGrid (required for sign-up)

1. **Settings → Sender Authentication → Authenticate Your Domain** for the domain in **EmailFrom**, and add the DNS records it lists. (A single verified sender works for testing.)
2. **Settings → API Keys → Create** with **Restricted Access → Mail Send** only. Put it in `SENDGRID_API_KEY`.
3. **Settings → Mail Settings → Event Webhook:** URL `<SiteUrl>/api/webhooks/sendgrid`; events Delivered, Bounced, Dropped, Spam Reports, Unsubscribes, Group Unsubscribes; turn on **Signed Event Webhook** and copy its verification key into `SENDGRID_WEBHOOK_PUBLIC_KEY`.
4. Update the stack with **EmailEnabled** `true` (all other parameters unchanged). The server is replaced with one that has email on; the site stays up.

Check: sign up with a real address; the confirmation arrives; the SendGrid activity feed shows it delivered.

### Stripe (test mode)

**Developers → Webhooks → Add endpoint:** `<SiteUrl>/api/webhooks/stripe-studios`, events listed in [BACKEND-GUIDE.md §11](BACKEND-GUIDE.md#11-stripe). Put the signing secret and test key in the secret, then `sudo arbor restart`.

### Card readers

1. Put a gateway entry in `ACCESS_SETUP_GATEWAYS_JSON` and the same secret in the Pi's `gateway_secret_file`; `sudo arbor restart`.
2. On the Orange Pi, change `backend_url` to the `SiteUrl` in the setup gateway config and in each `wifi_controller.py` config, then restart those services ([HARDWARE-GUIDE.md §6](HARDWARE-GUIDE.md#6-orange-pi-gateway)).
3. Readers don't change: they only talk to the Pi.

If records were moved from RLES with the old card key, existing readers and cards keep working once the Pi points here.

## 8. First administrator

1. Sign up on the site with the owner's email and confirm it.
2. Open a Session Manager shell on the app server and run:

   ```sh
   sudo arbor promote-owner owner@yourstudio.com
   ```

3. Sign out and back in. Give other staff roles from the staff workspace.

It refuses if the account isn't confirmed or an administrator already exists. After a move from RLES, use the existing administrator accounts instead.

## 9. Releasing updates

1. Make the package from the reviewed commit: `scripts/package-source.sh <label> <commit>`.
2. Upload it as `source/arbor-source.zip`, start the build, note the new tag.
3. **If the release adds migrations** (new files in `database/migrations/`), apply them first from a Session Manager shell:

   ```sh
   sudo arbor migrate <new-tag>
   ```

   It takes an RDS snapshot, waits for it, then applies the migrations using the new release. The running site keeps working: migrations are written to work with the previous release.
4. **Update the stack** with the new **ImageTag**. A new server starts; only if it passes its checks does it replace the old one. If you forgot step 3, the new server refuses to start, the update rolls back, and the old server keeps running.

**Rolling back an app release:** update the stack with the previous ImageTag. Leave migrations in place; the older release runs on the newer schema. Don't restore a database backup to undo an app release.

## 10. Backups and recovery

| What | How | Kept |
|---|---|---|
| Automatic RDS backups with point-in-time recovery | Daily, plus transaction logs | **BackupRetentionDays** (14) |
| Snapshot before every migration | `sudo arbor migrate` | Until deleted |
| Manual snapshot | `sudo arbor backup` | Until deleted |
| Final snapshot when the database is replaced or the stack deleted | CloudFormation `Snapshot` policy | Until deleted |
| Website files and images | Rebuilt from the source package; the S3 source bucket is versioned | — |
| Secrets | Secrets Manager (deleted secrets recoverable for 7 days) | — |

Copy snapshots to another region or account for disaster recovery (**RDS → Snapshots → Copy**), if the studio's recovery plan needs it.

### Restore the database

1. **Pick or make a snapshot.** For point-in-time: **RDS → Databases → arbor-db → Actions → Restore to point in time**, launch it as a temporary instance, then **Take snapshot** of it and delete the temporary instance.
2. **Update the stack:** **RestoreFromSnapshot** = the snapshot name, **DeletionProtection** `false`.
3. CloudFormation snapshots the current database, builds a new one from your snapshot, and replaces the server so it uses the new database.
4. Check the records, then update again with **DeletionProtection** `true` (leave **RestoreFromSnapshot** as it is; clearing it would rebuild an empty database).

Anything written after the chosen snapshot is lost.

## 11. Day-to-day operation

From a Session Manager shell on the app server:

| Command | Does |
|---|---|
| `sudo arbor status` | Service state, health check, running release |
| `sudo arbor logs [N]` | Recent app logs |
| `sudo arbor restart` | Re-reads secrets and restarts the app |
| `sudo arbor backup` | Manual database snapshot |
| `sudo arbor migrate TAG` | Snapshot, then apply a release's migrations |
| `sudo arbor promote-owner EMAIL` | First administrator |
| `sudo arbor psql` | Database shell (careful) |

- **Logs:** CloudWatch → Log groups → `/arbor/arbor/app` (kept 30 days) and `/arbor/arbor/build`.
- **Alarms** (with **AlertEmail**): no healthy app server for 5 minutes, more than 20 server errors in 5 minutes, database CPU over 80%, database under 2 GB free.
- **Patching:** RDS applies minor PostgreSQL updates in the Sunday maintenance window. Every stack update re-reads the latest Amazon Linux 2023 image; when a newer one exists, the app server is replaced with a patched one (rolling, the site stays up). Run a stack update with unchanged parameters once a month.
- **Scaling:** one server handles the studio's load comfortably (load test: 500 members, 45,000 requests, no errors). Sign-in rate limits are kept per server, so add servers only together with a shared limit store.

## 12. Costs

Approximate monthly cost in us-east-1 at on-demand prices, with light traffic. Check the [AWS Pricing Calculator](https://calculator.aws/) before committing.

| Item | Approx. per month |
|---|---|
| EC2 t4g.small + 20 GB disk + public IPv4 | $18 |
| Application Load Balancer | $18 |
| RDS db.t4g.micro, 20 GB, single zone | $14 |
| CloudFront, S3, ECR, Secrets Manager, CloudWatch | $5 |
| **Total** | **about $55** |

Optional extras: Multi-AZ database (**DatabaseMultiAz**) about +$14; Route 53 hosted zone $0.50; each build a few cents. The design avoids a NAT gateway (about $33/month) by giving the app server a public address with no open inbound ports.

## 13. Troubleshooting

| Symptom | Check |
|---|---|
| Update fails with "Received FAILURE signal" | The **Events** tab shows the end of the new server's setup log as the reason. For the full log, retry and connect to the new server while it runs: `sudo cat /var/log/arbor-bootstrap.log` |
| "the database is unreachable ... or this release has migrations that are not applied yet" | Run `sudo arbor migrate <tag>` on the current server, then update the stack again |
| "the database already has tables; nothing restored" | DatabaseSetup `restore` only loads into an empty database. For a fresh retry, delete and recreate the stack (DeletionProtection off) |
| Site shows the old version after an update | CloudFront caches pages for a few seconds; hard-refresh. Check the ImageTag in the stack parameters |
| Sign-up email never arrives | `EmailEnabled` true? `SENDGRID_API_KEY` set and `sudo arbor restart` run? Sender domain authenticated? `sudo arbor logs` for "provider refused" |
| SendGrid webhook 401 | Verification key in `SENDGRID_WEBHOOK_PUBLIC_KEY` doesn't match the one SendGrid shows |
| Stripe webhook 400 `INVALID_SIGNATURE` | `whsec_` from a different endpoint |
| Readers stopped after the move | Card key not copied (section 5), or the Pi still points at RLES |
| CodeBuild fails at `VERSION.txt is missing` | Upload a package made by `scripts/package-source.sh`, not a GitHub download |

More app-level troubleshooting: [BACKEND-GUIDE.md §15](BACKEND-GUIDE.md#15-troubleshooting).

## 14. What has been tested

| Part | How it was checked |
|---|---|
| CloudFormation template | `cfn-lint` (AWS resource specifications) passes |
| Build steps | The CodeBuild commands were run locally: image built from AWS's public image mirror, website extracted, cache rules applied |
| Server tool | Run for real against stand-ins (TLS-only PostgreSQL requiring certificate verification like RDS, a local registry for ECR, a stub `aws` command): new database setup with all migrations, app start and health check, rolling-update boot on an existing database, `migrate` with snapshot, `promote-owner`, and restore from both kinds of dump. This found and fixed two restore problems before handoff |
| App behind CloudFront | Requests carrying the site's address are accepted, others refused; API responses are never cached; page routing matches the app's own |
| SendGrid | 168 unit and 742 integration tests pass, including signed webhooks with real ECDSA keys |
| **Not yet done** | **A full deployment into a real AWS account, and live SendGrid delivery.** Do one end-to-end run (sections 3–8 with a test domain or the CloudFront address) and delete the stack before the studio's real launch |

### Removing everything

Set **DeletionProtection** `false` (stack update), then **Delete** the stack. A final database snapshot is kept; delete it under **RDS → Snapshots** when no longer needed. Empty and delete the two S3 buckets if CloudFormation reports them not empty.
