# Roles and permissions

SDTA-119 keeps old `member` (community member) and `admin` (super administrator)
identifiers so existing clients and accounts keep working. `staff`, `subscriber`,
`day_pass`, and `instructor` can be combined with those roles. Accounts have one
`primaryRole` and an array of assigned `roles`. The legacy `role` field remains
an admin/staff/member UI compatibility projection; it is not the primary role.
Access JWTs snapshot the primary assigned role and all assignments. Authorization
reloads database assignments on every request instead of trusting stale claims.

Student status is an independent `isStudent` modifier, as specified by the project
charter. It does not grant administrative access, a membership, a discount, or a
booking exemption. Existing student assignments are retained during migration and
backfilled into the modifier. Pricing/school-billing behavior belongs to payment
policy work, not authorization.

## Purchase roles (FR-006/FR-008)

`subscriber` and `day_pass` are not assigned. Staff screens show them as
`automaticRoles`, worked out on every read from what the member holds: subscriber
while an active membership hasn't ended (running or scheduled), day-pass customer
while an active pass for today or later exists. A suspended entitlement gives no
label while on hold. They carry no permissions (every account keeps a stored
primary role, community member at least) and the role API refuses them. Migration
062 removed the hand-set copies, moved any such primary role to `member`, and
logged each change with the system as actor.

## Editing roles

Only administrators can edit other accounts. The staff account screen selects
multiple roles, exactly one primary role from that set, and student status. The
API validates the set and optimistic revision, serializes changes, records the
before/after audit, rejects self-role changes and preserves the final active
administrator. The legacy `{role: ...}` request changes the previous primary role
but retains additional assignments; new clients send `{primaryRole, roles,
isStudent, revision, reason}`. Unknown historical classifications are not deleted.

## Route enforcement

Every protected route declares its access requirement where it is registered, with
one of the shared guards in `backend/src/middleware/permissions.ts`: a resource
permission (`requirePermission`), staff status plus a global permission
(`requireStaffPermission`), plain staff status (`requireStaff`), the admin role
(`requireAdmin`), or any signed-in account (`anySignedIn`). Ownership and other
record checks stay in the models/services. `backend/test/route-guards.test.ts` walks
the router and fails if a route outside its short public list has no guard, or if an
`/admin` route leaves staff status to the `/admin` prefix gate, which stays mounted as
a second line of defense. Personal grants are evaluated only for the authenticated
user. Admin endpoints protected by resource permissions require staff status plus the
relevant global permission.
Service-notice reads require staff/admin status; sending and resolving also require
the admin role and CSRF, without a resource-permission grant. Member membership
cancellation uses the own-entitlement read permission every `/me/billing` route
declares (the `/me/billing` prefix gate checks it too), then checks ownership and
CSRF; it has no separate update grant.
Global grants never come from request-body ownership or role fields. Explicit applicable denies override grants,
except the existing super-administrator bypass. Staff writes keep their existing
transaction-time permission and target-account checks. Equipment booking also
rechecks assignments/permissions under the locked user row.

Card readers are hardware, and hardware changes need administrative approval (CON-001).
Adding a reader, renaming or moving it, turning it on, and starting or cancelling guided
reader setup check `reader:update`, which migration 059 grants only to administrators. Staff
keep `user_access:update` for day-to-day card work (card scans, assigning, revoking and
reactivating cards, supervised access) and may still turn a reader off, as a safety action
that changes nothing else; turning it back on needs an administrator. To delegate reader
configuration, grant `reader:update` to that role.

Customer-role labels do not create paid entitlement. Existing membership/day-pass,
waiver, training, suspension, conflict, and ownership checks remain in place.
Instructor presence denies reservation creation even alongside a customer/admin
role, following BR-006 literally. Catalog availability explains this restriction.
The sponsor Q&A specifically prohibits booking on behalf of others; broader
instructor-plus-customer behavior still requires reconciliation before changing
this conservative rule. No new grant overrides that restriction.

## Source and review

- Jira SDTA-119 (primary/multiple roles and permission middleware)
- Project Charter: students are account modifiers
- Requirements: BR-006 instructor reservation prohibition
- Sponsor Q&A: instructors do not book on behalf of others

Migration 010 is additive and preserves users, credentials, sessions, role rows,
and existing permission denies. Fresh demo accounts set their primary role once;
re-running setup does not restore removed privileges. Studio rental routes
(`backend/src/studios/routes.ts`) use the same permission middleware, and creating a
rental rechecks `reservation:create` and the instructor restriction inside its
transaction. The full route table is in [Backend guide §3](BACKEND-GUIDE.md#3-api-organization).
