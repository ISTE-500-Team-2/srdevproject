# Legacy SQL sample logins

These accounts come from the legacy `ddl/collaboratory-insert.sql` script. **`npm run dev` does not load them.** The local development database has only the two demo accounts, `demo.member@collaboratory.invalid` and `demo.admin@collaboratory.invalid`, which you enter through the **Member demo** and **Admin demo** buttons. See [Get Started §3](GET-STARTED.md#3-run-the-site-on-your-computer).

The accounts below exist only in a database built from `ddl/collaboratory-db-create.sql` plus `ddl/collaboratory-insert.sql`, then migrated (`npm run migrate --prefix backend`). `backend/test/integration/sample-login.test.ts` builds such a database and checks these logins. The ddl scripts drop and recreate tables, so run them only on a new, empty database you created for the purpose ([Backend guide §10](BACKEND-GUIDE.md#legacy-ddl-scripts)).

The script stores bcrypt cost-12 hashes, not plaintext. Enter the test password in the login form, not the hash. These are public test accounts, not production credentials.

- johndoe@example.com: `JohnDemo123!`
- janesmith@example.com: `janesmith`
- JDeen1999@gmail.com: `1!J$$D!@`
- RoseyM@gmail.com: `MaryLamb428`
- MarkBar13@yahoo.com: `mYp@ssw0rd111` (inactive; login must remain blocked)
- KatKat@yahoo.com: `123barry987`

John's former `johndoe` password was shorter than the API minimum; use `JohnDemo123!`. Other sample passwords are unchanged.

An older database loaded with plaintext sample passwords can be fixed with `database/fixes/repair-sample-passwords.sql`. It updates only exact known sample IDs, emails and plaintext values, is safe to rerun, and does not touch already-hashed or other accounts. Do not rerun the full insert script over an existing database.

Never apply these scripts or the repair to a shared or production database. On the RLES server, the live site uses `arbor_email_dev` and the demo/NFC test app uses its own `arbor_mvc_dev`; see [environment separation](UNIFIED-ENVIRONMENT.md).
