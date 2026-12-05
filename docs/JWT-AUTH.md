# JWT authentication

Implements the authentication contract in the team's [System Architecture](https://docs.google.com/document/d/1CeyE5pD_pmIZr6uXAO0zj9VhvVfYmsID3w42Trb4ly4/edit), security model. This corrects the earlier JWT-cookie implementation.

## Request flow

Accounts use a unique, case-insensitive email address for sign-in. Registration
and profiles have no username field. See [email-only accounts](email-only-accounts.md)
for the API contract and migration procedure.

1. Password registration uses bcrypt with cost 12 through [bcryptjs](https://github.com/dcodeIO/bcrypt.js). Only the test suites lower it: their `test` scripts and the frontend integration config set `ARBOR_PASSWORD_COST=4` (about 1 ms per hash instead of 225 ms). Outside production that setting also accepts cost-12 hashes, so sample accounts still sign in; with `NODE_ENV=production` the server refuses to start if it is anything but 12. Reject new passwords longer than 72 UTF-8 bytes rather than silently truncating them. Previously stored scrypt credentials remain verifiable and upgrade on successful login when within that limit; longer legacy passwords stay scrypt until the person resets or changes their password. Plaintext fixtures never authenticate through password login.
2. Sign-in, email confirmation, demo sign-in and password change return `user`, `csrfToken`, `accessToken`, and `expiresIn`. Sign-up (`POST /auth/register`) returns 202 with `confirmationRequired: true` and no tokens; the account is created and signed in only when the emailed link is confirmed with the same password (`POST /auth/confirm`). A confirmation sign-in is not remembered. Completing a password reset returns 204 and does not sign in. HS256 access JWTs contain `sub`, `role`, `roles`, `jti`, `iss`, `aud`, `iat`, `nbf`, and `exp`. Default lifetime is 15 minutes. React holds the access token in module memory only and sends `Authorization: Bearer ...`; no localStorage, sessionStorage or access-token cookie.
3. The independent random refresh token is stored in an HttpOnly, SameSite=Lax `arbor_refresh` cookie scoped to `/api`, Secure in production. Refresh family lifetime is absolute from sign-in: 30 days with Remember me (persistent cookie), otherwise 12 hours (browser-session cookie), so a restored browser session on a shared computer cannot extend it.
4. On reload/401, the client fetches `/auth/csrf` (which answers `csrfToken: null`, not 401, when there is no live refresh family; the client then treats the visit as signed out without calling refresh), then POSTs JSON to `/auth/refresh` with the CSRF header and browser-owned cookie. Same-origin response access and Origin/Fetch-Metadata/JSON checks protect renewal. Concurrent requests within one page share a renewal promise, and tabs take turns through a Web Lock (`arbor-session-renewal`), so each tab renews with the cookie the previous renewal set. The cookie alone never authorizes ordinary API requests.
5. Rotation locks the family transactionally, consumes the old refresh token (recording when) and issues a new refresh/access pair; it also retires any other live token in the family. A token consumed in the last 15 seconds (`refreshReuseGraceSeconds`) is most likely a second tab or a reload that lost the refresh response, so it gets a successor of its own instead of ending the sign-in, and `/auth/csrf` still answers for it. Reuse does not restart that window. Reusing a consumed token after the window, with valid CSRF, revokes the entire family, including all its access tokens. An additive migration adds `app_refresh_token.consumed_at`; tokens consumed before it have none, so their reuse still revokes.
6. Protected routes verify signature, HS256-only algorithm, token type, required identity/role/time claims and issuer/audience. The token hash/subject must match an unexpired registry row belonging to an active refresh family. Current account status/roles are fetched from PostgreSQL; role claims are a snapshot, never a substitute for current permission checks.
7. Writes retain CSRF and origin checks. Logout revokes the entire refresh family and clears the refresh cookie. A successful re-login revokes the prior family presented by that browser; other browser families remain independent. Completing a password reset revokes every family for the account; changing a password revokes every family and issues a new one to the browser that made the change.

## Lifetime configuration

`JWT_ACCESS_SECONDS`: default 900, allowed 1–3600. `JWT_REFRESH_SECONDS`: default 2592000, allowed 1–7776000. These are nonsecret duration settings. Refresh rotation never extends the family's absolute expiry. Expired families and sessions are deleted whenever a new sign-in is created. Signing-key replacement invalidates existing access tokens, but unrevoked refresh families can issue new ones; incident response must also revoke families when needed. Multi-key rollover is not implemented.

## Signing key configuration

**Production:** provision at least 32 cryptographically random bytes through the deployment's secret manager, mount the key as a read-only file readable by the app user, and set `JWT_SECRET_FILE` to its path. This setting contains only a path, never the key itself. Startup rejects a missing/unreadable/undersized key. Production never generates a fallback, and all replicas must use the same mounted key. Keep key material out of Git, chat, command arguments and logs.

**Local development:** absent `JWT_SECRET_FILE`, the app generates a private 32-byte key at `.local/jwt-signing.key` relative to its working directory. `JWT_DEV_KEY_FILE` optionally changes that development-only location. File creation is atomic, mode 0600, under a private directory; subsequent starts reuse it. A supplied `JWT_SECRET_FILE` must already exist even in development. An existing undersized key is never silently replaced.

**Docker demo:** Compose uses `/app/.local/jwt-signing.key` on the separate `mvc-auth` named volume, owned by the non-root app user. The key therefore survives container recreation as well as application restart. The volume is not part of the image; `.local` is excluded from Git and Docker build context. Keep the auth volume if preserving active demo sign-ins. Local hot reload and the Docker demo have independent development keys/sign-ins.

## Upgrade and scope

Apply additive migration `004_refresh_tokens.sql` with the normal migration command, after migration 003. It adds refresh families/hashed rotation records and the session-family foreign key; existing business data and historical migrations remain unchanged. No reset is needed. Legacy access cookies are rejected and cleared on the next successful login, so users sign in once after upgrade.

Password reset, email change and sign-up confirmation are described in [Backend guide §4](BACKEND-GUIDE.md#4-authentication). Roles and permission checks are in [Roles and permissions](rbac.md).

## Verification

Unit and PostgreSQL HTTP tests cover bcrypt/UTF-8 limits, legacy credential upgrade, configurable lifetimes, signed claims, tampering, expiry, live roles/status, subject binding, no cookie-only access, refresh rotation/reuse/concurrency, origin/CSRF, logout and restart. React-to-PostgreSQL tests exercise member and real staff workflows, memory-cleared reload and empty persistent browser storage. Docker CI verifies both access and refresh after container recreation. No physical-device or production deployment validation is implied.
