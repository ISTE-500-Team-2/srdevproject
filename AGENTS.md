# Instructions for AI agents

Read [docs/GET-STARTED.md §7](docs/GET-STARTED.md#7-instructions-for-agents) before changing anything. It covers setup, running the site, signing in through the API, testing and the project's rules. The essentials:

- **Check:** `npm run verify` runs CI's app checks (needs Docker); `npm run verify -- --full` adds the reader, Docker image and AWS checks CI also runs; `npm run verify -- --quick` skips Docker. When you change code, run it before you start and before you report back, and paste its summary. Hosting-only or hardware-only tasks that change no files don't need it.
- **Own database:** prefix every `npm run dev` and `npm run dev:stop` with `ARBOR_DEV_DB=agent-<name>`, so your migrations never reach the sample database people use.
- **Run:** `ARBOR_DEV_DB=agent-<name> npm run dev` serves http://localhost:5173 (website) and http://localhost:8080 (API) with sample data. Run it in the background, wait for `/api/config` as §7 shows, and stop it with `ARBOR_DEV_DB=agent-<name> npm run dev:stop`.
- **Never** connect to the RIT server, the live database, AWS, the Orange Pi, or Stripe, Brevo or SendGrid with real keys. Use only the local Docker databases.
- **Exceptions, when the person asks for them:** setting up or running the site on AWS ([docs/AWS-DEPLOYMENT.md §3](docs/AWS-DEPLOYMENT.md#3-instructions-for-agents), with `npm run aws`), and setting up readers or the Orange Pi ([docs/HARDWARE-GUIDE.md](docs/HARDWARE-GUIDE.md#instructions-for-agents)).
- **Never** run `ddl/` scripts on an existing database, edit an existing migration, commit secrets, or switch Stripe to live mode.
- **Say what you couldn't test** (real email, payments, AWS, readers) instead of claiming it works.
