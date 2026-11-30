# Equipment reservation payments

Equipment reservations now use the configured machine's hourly rate multiplied
by the selected whole hours. A $7 hourly rate costs $7 for one hour and $14 for
two hours. The backend calculates integer cents from the database rate; the
browser's total is checked for stale pricing and cannot override the charge.

The reservation form shows the total and opens hosted Stripe Checkout. Paid
equipment is held as `pending` for a 31-minute checkout window. Only a matching
canonical Stripe session with `status=complete` and `payment_status=paid` confirms
the reservation, creates its payment record, and queues its confirmation and
receipt. The return URL itself never confirms payment. Signed webhooks and reads
of the member's reservations reconcile payment; repeated callbacks cannot create
another payment or confirmation. This follows Stripe's
[Checkout fulfillment guidance](https://docs.stripe.com/checkout/fulfillment).

An unfinished checkout can be resumed or cancelled from My reservations. An
expired unpaid Stripe session releases the equipment slot. Provider outages and
ambiguous creation responses retain the hold until the original session can be
verified; retry uses the same Stripe idempotency key and quoted rate/name.
Unresolved creation attempts older than 23 hours require staff reconciliation.
Paid bookings must start at least 30 minutes in the future to allow checkout.
An explicitly configured $0 rate confirms without payment; a missing rate blocks
booking. Existing reservations retain their status and history.

## Setup

This uses the application's shared Stripe configuration, which runs in **test
mode** by default. Live charges need an explicit `STRIPE_MODE=live` and the
approvals listed in [Stripe test and live mode](stripe-requirements.md#test-and-live-mode).

1. Run `npm run migrate --prefix backend` against the intended database before
   releasing the code. Equipment checkout starts with additive migration
   `035_equipment_checkout.sql`; `049_equipment_refund_retry.sql` adds refund
   tracking.
2. Configure backend `STRIPE_TEST_SECRET_KEY`,
   `STRIPE_STUDIO_WEBHOOK_SECRET`, and `APP_ORIGIN` as documented in
   [studio rentals](studio-rentals.md). Never use a `VITE_` prefix for secrets.
3. Route these events to `POST /api/webhooks/stripe-studios`:
   `checkout.session.completed`, `checkout.session.expired`,
   `checkout.session.async_payment_succeeded`, and
   `checkout.session.async_payment_failed`, plus `refund.created`,
   `refund.updated` and `refund.failed` for refunds. Keep the existing
   membership/pass event subscriptions too. The full list is in
   [Backend guide §11](BACKEND-GUIDE.md#webhook).
4. For local development, put the two Stripe settings in root `.env.local`
   (see `.env.example`). Both `npm run dev` and `npm run dev:email` read them
   for the backend. The launcher supplies `http://localhost:5173` as the return
   origin and does not pass Stripe secrets to the frontend process. For local
   callbacks, run
   `stripe listen --forward-to localhost:8080/api/webhooks/stripe-studios`
   and use its signing secret.

When Stripe is configured, paid equipment bookings use hosted Checkout. If it is
not configured, clients submitting a fresh server-issued price quote can save a
front-desk payment record; unquoted paid requests fail closed. Bookings made in
the staff Reservations workspace send `payAtDesk: true` (staff and admins only):
they take that front-desk path even when Stripe is configured, so the booking is
confirmed at once with a pending payment that staff record in Payments, and the
30-minute checkout lead time does not apply. Cancellation retains the existing
24-hour notice rule. Cancelling a paid reservation does not automatically refund
it; the member is told to contact staff. Changes to checkout-backed bookings are
blocked until payment is reconciled, so a staff edit cannot confirm an unpaid hold
or silently change the purchased hours or machine.

For machines configured to require waivers, all current required agreements must
be signed and approved, with any expiration covering the whole reserved session.
The same waiver and certification checks run before creating or resuming Checkout,
on an idempotent reservation retry, and before payment confirms the booking. Staff
booking for someone else uses that member's requirements. An unpaid or paid hold
whose waiver was revoked stays unconfirmed; after valid signing, the original
paid session can reconcile without another charge. The equipment page disables
payment and links to waivers/certifications when eligibility is missing. Machine
requirements are unchanged: CNCs and lathes require waivers; laser engravers keep
their existing configured requirement.

## Refunds

Staff refund a card-paid booking from the Payments workspace
(`POST /api/billing-management/equipment/:id/refund`, which needs the
`payment:update` permission and a reason). The refund is for the full amount to
the original card, in Stripe test mode, and is recorded in the change log with the
reason. Refunding does not cancel the booking; a cancelled paid booking shows as
"refund due" in Payments until it is refunded. Staff cannot refund a payment on
their own account, and only administrators refund a staff account's payments.
Refunds made in the Stripe dashboard arrive through the same webhook and are
recorded against the booking. When a refund succeeds, the payment is marked
refunded and an email is queued to the payer; a failed refund leaves it paid and
tells the payer to contact staff. Pending refund work is retried by the background
reconciliation job. A refund that doesn't match the original payment is refused
with `RECONCILE_REQUIRED`. A booking paid at the front desk is refunded as a
recorded payment, not through Stripe.

## Verification

`backend/test/integration/equipment-payments.test.ts` uses a disposable PostgreSQL
database with mocked Stripe API responses, including signed webhook requests.
It covers hourly totals, unpaid/paid gating, amount/identity mismatch rejection,
duplicate and stale callbacks, expiry and cancellation, ownership, missed
webhooks, missing configuration/rates, free equipment, lost-response retries,
and definitive creation failures. Frontend tests check the displayed total,
redirect before confirmation, pending return state, and checkout cancellation.
These tests do not claim an actual Stripe card transaction or deployment.

`backend/test/integration/equipment-waivers.test.ts` also checks missing,
unapproved, expired and superseded waivers, expiration before the booking ends,
staff-assisted checkout, resume/retry enforcement, certification requirements,
and payment reconciliation after waiver approval is restored.

`backend/test/integration/staff-card-refunds.test.ts` covers staff refunds,
refunds made in the Stripe dashboard, repeated requests, failed refunds and
permission checks.
