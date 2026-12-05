# Brevo notifications — implementation and review guide

This change replaces the planned SendGrid integration with Brevo. It is a PR for
Matt to review, **not deployed**. A controlled test through the real transport was accepted and reported delivered by Brevo on September 17.

## Confirmed decisions (2026-09-17)

- Sender/reply-to: `arborcollaboratory@yahoo.com`.
- Footer: `1449 Wiseburg Road, White Hall, Maryland 21161`.
- Every user may disable **all** notification emails, including queued notices.
- Reminder scheduling uses the user's IANA time zone, editable in Profile.
- The 98% target means automated provider acceptance **on time**, not inbox delivery.
- Brevo replaces SendGrid. Account handoff is deferred until project completion.
- Retain the architecture's `The Crafty Studio` display name, configurable by env.

## Architecture

Business transactions write an outbox row in the same PostgreSQL transaction as
the business change. HTTP requests do not wait for Brevo. A worker claims pending
rows with database locks/leases, rechecks active user/opt-out/source validity, then
calls the provider. Unique event keys prevent repeated actions/scans from adding
duplicate notices. Templates render escaped HTML and plain text with identities,
address and a Profile preferences link. A signed-waiver event keeps the accepted
text/version, signer's name and recorded signing time in its immutable payload.
The signed-waiver email includes the completed document in its body and a UTF-8
personalized attachment such as `SIGNED_Edwin_Chen_Equipment_Waiver_2030-01-01.txt` matching the profile download, including the waiver
name, version, electronic signature and recorded signing time. Attachments use
Brevo's [base64 content format](https://developers.brevo.com/reference/send-transac-email).
Signed copies follow the member's notification preference and require email
delivery to be enabled in the backend environment.
Filenames start with `SIGNED_`, use the signer, waiver title and date recorded at signing, replace spaces and
unsafe filename characters with underscores, and retain the `.txt` extension.

Apply additive migrations `006_notifications.sql`, `007_email_confirmation.sql` and `009_brevo_delivery_events.sql` through the existing migration
runner before running the updated server. The reader-health scan also requires
`035_mvp_requirement_gaps.sql`. Existing users default to notifications
enabled and `America/New_York` until they set their time zone. Existing waiver
records get **no invented expiration date**; their new `expires_at` stays NULL.
New registrations capture the browser time zone; changing Profile's time zone
reschedules pending, not-yet-attempted reminders.

### Runtime and safe defaults

Automatic reader monitoring and real sending are disabled unless
`EMAIL_ENABLED=true` with valid email configuration. Enabling email is rejected when
`ENABLE_DEMO_LOGIN=true`; the existing synthetic Docker demo remains email-off.
Supply these variables to the backend environment only (never commit API keys):

```text
EMAIL_ENABLED=true
BREVO_API_KEY=<provided privately at runtime>
APP_ORIGIN=https://your-real-application-origin
ENABLE_DEMO_LOGIN=false
EMAIL_FROM=arborcollaboratory@yahoo.com
EMAIL_REPLY_TO=arborcollaboratory@yahoo.com
EMAIL_FROM_NAME=The Crafty Studio
EMAIL_POSTAL_ADDRESS=1449 Wiseburg Road, White Hall, Maryland 21161
EMAIL_WORKER_INTERVAL_MS=1000
BREVO_WEBHOOK_TOKEN=<independent random secret, at least 32 characters>
```

The RIT deployment explicitly uses `EMAIL_WORKER_INTERVAL_MS=1000` (one second),
the minimum accepted interval. Keep this backend runtime override when recreating
the container; Git merges do not update a running container’s environment. The
code fallback remains 60000 ms when the variable is absent. Only one tick runs
at a time per process, and database leases coordinate job claims. Idle ticks
poll PostgreSQL; they do not send empty requests to Brevo. This reduces queue
polling latency, not provider or inbox delivery time. Retry/backoff rules and
daily sending quotas are unchanged.

Each tick sends due mail to one person, such as a password reset, before an
administrator's announcement to every account, even one still sending after its
hour has passed. Within each group the nearest deadline goes first. The
announcement is queued in one statement with a one-hour deadline; personal mail
and reader alerts to staff keep five minutes. A tick keeps sending while full
batches of 20 come back, for up to three quarters of an interval, so the next
tick is not skipped. It stops early after a retryable rejection or an
unconfirmed send.

The worker scans expiration sources at startup and daily, and dispatches every
minute by default. It schedules at 09:00 in the user's zone **eight calendar days**
before expiration, leaving retry time before the strict seven-elapsed-day deadline.
09:00/eight days and the five-minute immediate-event target are implementation
defaults, **not stated requirements**. Short-lived waiver reminders also queue at
signing. New reminders for records granted at or after the seven-day deadline are
excluded from the on-time metric; manual waiver expiry uses the assignment time.
Late discovery of a record granted with enough lead time still counts as a miss.
Existing pending reminders keep their SLA flag. Exclusion does not meet the literal
seven-day notice requirement, and queueing is not immediate provider delivery.

Explicit rate-limit rejection retries with bounded backoff. Timeout/network/5xx or
expired in-flight leases are `uncertain`, not automatically replayed: the provider
may already have accepted the message. Check Brevo logs before manual recovery.
Do not claim exactly-once delivery across HTTP failures.

### On-time metric

`notificationMetrics(db)` reports eligible deadline-passed notices and those with
provider acceptance at/before the deadline. The percentage is `100 * on_time /
eligible`; an empty denominator reports no measurement, not 100%. Notices suppressed
or genuinely superseded before their deadline, and new reminders whose grant or
expiry assignment left a week or less, are excluded. Opting out or changing
a source after a missed deadline does not erase the miss. Pending/failed/uncertain late notices are
not successes. Brevo acceptance does **not** prove inbox delivery. Delivery events are stored separately from acceptance. POST `/api/webhooks/brevo` requires the configured bearer token, validates events, deduplicates retries and retains callbacks that arrive before the send response. The `app_notification_delivery_status` view joins events to their outbox records. Unsubscribe callbacks disable all emails for the matched account; callback recipient addresses cannot change another account.

## SendGrid

`EMAIL_PROVIDER=sendgrid` sends through SendGrid's v3 Mail Send API instead of
Brevo. Unset, or `brevo`, keeps Brevo with no other change. Outbox, retries,
templates and opt-out work the same with either provider.

```text
EMAIL_ENABLED=true
EMAIL_PROVIDER=sendgrid
SENDGRID_API_KEY=<provided privately at runtime>
SENDGRID_WEBHOOK_PUBLIC_KEY=<verification key from the signed Event Webhook>
```

Account setup:

1. **Sender.** Under Sender Authentication, authenticate the sending domain and
   add its DNS records. `EMAIL_FROM` must be on that domain or be a verified
   single sender.
2. **API key.** Create a Restricted Access API key with only **Mail Send**
   turned on. Put it in `SENDGRID_API_KEY`. A 401 or 403 from SendGrid is logged as
   the provider refusing the studio account; emails stay queued until it is fixed.
3. **Event Webhook.** Add an Event Webhook with the Post URL
   `https://<site>/api/webhooks/sendgrid`. Select Delivered, Bounced (includes
   blocks), Dropped, Spam Reports, Unsubscribes and Group Unsubscribes. Turn on
   **Signed Event Webhook** and copy its verification key into
   `SENDGRID_WEBHOOK_PUBLIC_KEY`, then restart the app.

SendGrid accepts a message with HTTP 202 and its ID in `X-Message-Id`; a 2xx
without that header is recorded as `uncertain`, never resent. The webhook checks
the ECDSA signature over the timestamp and raw body, and refuses requests more
than 10 minutes old (401) or without a key configured (503). Events are matched to
outbox rows by the part of `sg_message_id` before the first `.`, and stored in
`app_brevo_delivery_event` under Brevo's names, so metrics and unsubscribe
handling are shared:

| SendGrid event | Stored as | Effect |
|---|---|---|
| `processed` | `request` | |
| `delivered` | `delivered` | Counts as delivered |
| `deferred` | `deferred` | |
| `bounce` (type `bounce`) | `hard_bounce` | Counts as delivery failed |
| `bounce` (type `blocked`) | `blocked` | Counts as delivery failed |
| `dropped` | `blocked` | Counts as delivery failed |
| `spamreport` | `spam` | |
| `unsubscribe`, `group_unsubscribe` | `unsubscribed` | Turns off the member's notifications |
| `open`, `click` | `opened`, `click` | |
| anything else | ignored | |

## Coverage and boundaries for review

Wired existing flows: account created, newly signed waiver with copy, equipment
reservation and cancellation, staff-issued membership/day pass and payment records,
payment status/refund changes, studio booking/cancellation, membership renewal,
membership/studio/delayed day-pass payment failure, and system issues/restoration
from reader checks and admin notices. Automatic system-issue detection covers silent
readers only; notices target active accounts and respect opt-out. Preferences have
authenticated GET/PATCH endpoints at `/api/me/notifications`; PATCH retains normal CSRF protection.

Training notices (FR-048): a member whose own equipment booking, or resumed online
payment, is refused for missing or expired training gets a `certification_required`
email naming the equipment and certification, with a link to Classes. It is queued in
its own transaction after the refusal rolls back, at most once per member,
certification and studio day; a notice that fails to queue is logged and the refusal
is unchanged. Staff booking for someone else see the refusal and mail no one. Staff
revoking a certification queues `certification_revoked` in the same transaction; the
staff reason stays private, so the email says to contact the studio.

Studio booking alerts (NFR-003): staff and administrators get a staff copy of every
studio booking and cancellation. Profile → Notifications shows them a separate
"Studio booking alerts" switch (`studioBookingAlerts`, returned only for staff
accounts; migration `060_staff_studio_booking_alerts.sql`, default on). Turning it off
stops those copies, including pending ones, and leaves all their other email alone.

Scheduler supports certification renewal/end dates, explicit waiver expiration,
and membership expiration. Membership expiry is not an auto-renewal charge;
recurring-billing notices come from the separate billing flow, and a card
subscription period that Stripe will renew gets no expiry reminder. Once a member
turns off auto-renew, the period ending on its cancellation date gets one.

Templates also cover sources not yet wired: account-creation failure, account
closure, the staff copy of a certification revocation and role changes. A template alone does not
mean that event is wired. Account-creation failures may have no persisted user to
target; no unsolicited notice is sent to arbitrary failed-registration addresses.

## Confirmation and waiver controls

New accounts remain pending until a single-use confirmation link is consumed.
Existing accounts remain confirmed. Tokens expire after 24 hours (an implementation
default), are stored hashed, and are sent in a URL fragment. The page explicitly
POSTs confirmation so a mail scanner's GET cannot consume the link. The page also
asks for the password chosen at sign-up and the server checks it, so a link from a
stranger's sign-up of the same address (it still lands in the owner's inbox) can never
create the account with the stranger's password. Confirmation creates the login session. Resend and email correction require the pending account's
password, have a 60-second cooldown and invalidate older links. Email-off environments
show that delivery is disabled; demo users remain available without registration.

Staff → member details lets an authorized admin set or clear waiver expiry with a
reason and stale-edit protection. Changes are audited and refresh pending reminders.
Expired waivers no longer satisfy eligibility; re-signing preserves the old record.
Profile and authorized admin views download the signed text/version/signature from
the original snapshot, even when the user opted out of email. Legacy records without
a saved snapshot report that the copy is unavailable instead of recreating one.

## Requirement traceability / tracking updates

- SDTA-139 foundation: FR-013–017 (all user types, subject, postal address,
  sender/recipient and opt-out), NFR-002/003.
- SDTA-140 templates: FR-027/028/030–034/063–068; distinguish wired sources above.
- SDTA-141 scheduling: FR-045, BR-010 (one week), BR-009 (98% as clarified).
  FR-056 auto-renewal notification is queued by the recurring-billing
  `invoice.upcoming` handler.
- SDTA-142 now records the confirmed all-notifications opt-out policy.

Live source documents checked before coding:
- [Requirements](https://docs.google.com/spreadsheets/d/184RKIAmphd5ZCQp4SQwmov3Lg6HmdlOM2bpWs5Ei1vQ/edit)
- [Architecture](https://docs.google.com/document/d/1CeyE5pD_pmIZr6uXAO0zj9VhvVfYmsID3w42Trb4ly4/edit)
- [Use cases](https://docs.google.com/document/d/1ivzrEd9E1mOIvG0llNb8ptt4l26qe7HpIP3UzzUibGM/edit)

The live architecture document and SDTA-139 through SDTA-142 were updated and
read back on September 17. The tickets link this PR and do not claim deployment.

## Checked live / activation after review

Brevo reports transactional relay enabled and the Yahoo sender active. One controlled
email sent with this code to the team mailbox was accepted at 22:00:06 UTC on
September 17 and reported delivered at 22:00:11 UTC. This establishes one real
provider delivery, not a 98% service record or guaranteed inbox placement.
Brevo rewrites the Yahoo sender to `arborcollaboratory@12181182.brevosend.com`;
reply-to remains the team Yahoo address.

After review and deployment, set the backend-only API key, app origin and independent
webhook secret. In Brevo's transactional webhook configuration, use the public HTTPS
URL ending `/api/webhooks/brevo`, enable delivery/bounce/unsubscribe events and configure
Bearer authentication with the same `BREVO_WEBHOOK_TOKEN`. Do not put the secret in
the URL. The endpoint returns 503 if unconfigured and 401 for incorrect authentication.
A public callback has not been registered because this branch has not been deployed.
Review pre-enable queued notices before turning on the worker. Never enable delivery
against synthetic/demo recipients. Account handoff remains deferred.
