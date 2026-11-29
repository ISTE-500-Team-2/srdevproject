# ARBOR: Start Here

ARBOR is your studio's member website and staff workspace. Members choose memberships and day passes (paid at the front desk for now; see the limits below), sign waivers, book equipment, rooms and studios, and sign up for classes. Staff manage members, plans, payments, training and check-ins, and every staff change is logged.

## What's in this folder

| Document | For | What it covers |
|---|---|---|
| **1 Start Here** (this guide) | You | What you're getting, what to decide, what to do in what order, costs and limits |
| **2 Setting Up ARBOR on AWS** | Whoever sets up the website | Putting ARBOR on your own Amazon Web Services account, releasing updates, backups and recovery |
| **3 ARBOR Database Overview** | You and whoever runs the website | What information ARBOR keeps and how it's protected |
| **{{package}}** | Whoever sets up the website | The complete ARBOR source code, version **{{version}}** |

To check the source code file arrived undamaged, compare its checksum with the one below. On a Mac, run `shasum -a 256` and the file's name in Terminal; on Windows, `certutil -hashfile` and the file's name followed by `SHA256` in Command Prompt.

`{{sha256}}`

## Where ARBOR runs today

While we built and tested ARBOR, it ran on a server at RIT. We lose access to that server on **December 12, 2026**. Before then, everything that involves RIT has to be done: exporting the records and the card key if you keep them, making your account an administrator there, rehearsing the record move with a practice export (with email off), and getting the readers and gateway, with access to the gateway, from us (we'll agree with you how and when they're delivered). The rest of the AWS setup can finish afterwards, but the site is offline in between. We planned from the start to move it to your own Amazon Web Services (AWS) account, and document 2 explains how to set it up there.

## Who should do the setup

We recommend having an **AI coding agent** do the setup (for example Claude Code), run by someone comfortable typing commands and using the AWS console. We built the setup for this: the agent runs the technical steps and stops whenever a person has to act or decide. A technician can follow the manual steps in document 2 instead.

Either way, you own every account, and nobody needs your own passwords. Document 2 explains how to give limited access instead.

## What you need to do

| When | Step | Time |
|---|---|---|
| First | Open a new AWS account for the studio at aws.amazon.com, used only for ARBOR (you'll need a credit or debit card and a phone). Choose the **paid plan**: the free plan closes the account after six months. Turn on two-step sign-in (AWS calls it MFA) and set a monthly budget alert of about $75. Do this a few days early: AWS sometimes takes a day or two to unlock a new account for building websites | 20 minutes, plus waiting |
| First | Name who will look after the website: a technician, or someone comfortable running an AI coding agent for you. They do the setup, monthly updates and anything that breaks. Budget for their time or the agent's subscription. Name them well before December 12: they send us their SSH public key (a file their computer makes), and we add it to the gateway while we can still reach it. In case that key doesn't work at the studio, we'll also hand over the gateway's password privately and show it working at the gateway's own screen and keyboard before we pack it | A decision |
| First | Decide whether to **start fresh** or **keep the records** from RIT's server (members, memberships, payments, waivers, check-ins). Those records include our test and demonstration accounts, so we'll go through which ones are real with you. If you want to keep them, tell us well before December 12, 2026; after that we can't reach the server. You can't switch later without rebuilding the site. Starting fresh means members sign up again, every card is enrolled again, and whoever runs the website adds your rooms from a list you give them (there's no screen for adding rooms); keeping the records keeps their accounts, passwords and cards, but nothing changed at RIT after the export comes across | A conversation |
| First | If you keep the records: sign up on the RIT site (https://collaboratory.webdev.gccis.rit.edu) and tell us, so we can make that account the administrator before the export. Agree with us on the time of the final export, before December 12, and tell members and staff when bookings, payments and check-ins on the RIT site stop, what to do while the site is moving, and the new address | 5 minutes, plus a conversation |
| First | Choose the address emails come from; someone at the studio needs to read that mailbox. Use an address at a domain you own, with the login for wherever that domain's settings (DNS) are managed. With a Yahoo or Gmail address, Brevo has to send from an address of its own on your behalf, and more messages land in spam. Also choose an address for outage alarms | A decision |
| First | Choose the web address: a new address on your own domain (such as arbor.yourstudio.com), which needs the same DNS login, or, to start with, the address AWS provides. Changing it later means updating the email, Stripe and reader settings too | A decision |
| During setup | Make an administrator sign-in for whoever does the setup (document 2, section 4); don't share your own. When setup finishes, delete the agent's access key (document 2, section 2). Keep the administrator sign-in, with two-step sign-in on, for as long as that person looks after the website, and delete it when they stop: they need it to make a new key for each monthly update, for the reader move, and when an alarm arrives. If you delete it, you'll have to sign in to AWS yourself and make them a new one each time (document 2, section 4). With an AI agent they use it to give the agent limited access, practice a backup restore, and delete the test setup; restoring a backup later needs administrator access again. After launch, also decide who can approve and carry out an emergency restore, and make sure they can get administrator access quickly and know where the source package and settings file are kept | 10 minutes |
| During setup | Open an email account with **Brevo** (free for up to 300 emails a day) or SendGrid (paid after a trial). New members confirm their email address before they can sign in, so sign-up doesn't work until email does | 30 minutes |
| During setup | Optional: open a **Stripe** account to try card payments in test mode on the test setup. Leave Stripe off the real site: with test keys there, anyone could "pay" with a test card number and get a real membership. Staff take real payments outside ARBOR and record them at the front desk | 20 minutes |
| During setup | Do one complete test setup first: check that a sign-up email arrives and practice restoring a backup, then delete the test and set up the real site (document 2, section 16). If you also practice loading the RIT records, keep email off on that copy; on the real site, emails still waiting from RIT are reviewed and cancelled before email goes on (document 2, sections 7 and 16) | An afternoon |
| After setup | Click **Confirm subscription** in the email AWS sends to the alarm address; no outage alarms arrive until you do. Keep the settings file whoever set it up hands you (document 2, section 2) | 5 minutes |
| After setup | Once email works, you sign up on the new site, and whoever set it up makes your account the administrator; then sign out and back in. If you kept the records, you already have an administrator account from RIT instead; close each of our accounts (**Members**, open the account, **Account status → Change → Closed**, give a reason and save), cancel any future test bookings (machines and rooms under **Reservations**, studio rentals under **Studios**, classes under **Classes**), and check your reports against your own records. If the test history makes the reports unusable, settle that with us before choosing to keep the records. Then give your staff their roles: each person signs up and confirms their email first, then in the staff workspace go to **Members**, open them, and next to **Roles** choose **Change** | 10 minutes |
| Before the readers move | Have ready: a Wi-Fi network the readers can join (2.4 GHz with a password; a 5 GHz-only network, a guest network with a sign-in page, or one that asks for a username won't work), with the readers and gateway on the same network and able to reach each other (guest or device isolation switched off for them), and with access to the internet for the time; the login to your router, to give each device a fixed address; a power outlet and an Ethernet port near the gateway (or good Wi-Fi there); a screen with an HDMI cable and a USB keyboard for the gateway, in case the key sign-in doesn't work or it will use Wi-Fi (we give you its password before December 12); a power outlet near each reader, with a USB charger; good Wi-Fi where each reader will be mounted; a Mac or Linux computer for the move; and cards or fobs for members (any ISO 14443A card, such as MIFARE or NTAG). You'll type the Wi-Fi password into the setup yourself; nobody needs it in a message | A check |
| Before inviting members | Review the starting prices, plans, policies and waiver wording in the staff workspace (**Billing → Plans** for plans and prices, **Certifications & waivers** for waivers and training, **Classes**, **Equipment** and **Studios** for what can be booked; on a fresh database, studios can't be booked until you set and confirm each one's rate and cancellation policy, and machines marked as needing a waiver, such as the lathes and CNCs, can't be booked until you publish a waiver under **Certifications & waivers → Waivers & policies** with **Required for** set to **Equipment marked as requiring a waiver**). They're values we used during the project, such as a Monthly membership at $95 and a Day pass at $25, and only you can approve them | An afternoon |

Passwords and keys never go by email or chat. If you keep the records from RIT's server, we'll hand over the records file and the card key privately.

## What it costs

About **$55 a month** at Amazon's current prices with the recommended setup, plus a few cents for each update. A second standby copy of the database adds about $14 a month. Check Amazon's pricing calculator before you commit; the budget alert from the first step will warn you early. Not included: your technical contact or AI agent, SendGrid if you choose it over Brevo (about $20 a month after its trial), and backups kept from before updates or made by hand (about $2 a month each until someone deletes them). The standby copy of the database takes over if the main database fails; the website itself still runs on one server, so it can be offline for a few minutes while AWS replaces it. Also budget for the test setup (a few dollars) and any domain registration. A budget alert only emails you; it doesn't stop charges.

## Keeping it running

| If | What happens |
|---|---|
| The web server fails | AWS replaces it automatically |
| An update causes a problem | One command puts the previous version back; member records stay as they are |
| Records are lost or damaged | The database is backed up every day, and you can restore it to any minute in the last 14 days. A backup is also taken before every update that changes the database |
| Something stops working, or an alarm email arrives | Whoever runs the website checks it with `npm run aws -- status` and `npm run aws -- server logs 200`, then document 2, section 15. Our team isn't on call after the handoff, so name your own technical contact (a person, or someone who runs an AI agent for you) before you launch |
| A reader blinks yellow or stops reading | First check the gateway (the small Orange Pi computer, which has to stay on all the time) is plugged in and the studio Wi-Fi is working. Then unplug the reader for 5 seconds. If that doesn't fix it, your technical contact follows the hardware guide's troubleshooting section. Readers refuse every card while the website or the studio's internet is down |
| You want a bug fixed or a feature added, such as live card payments | That needs a developer you hire. The source package is everything they need |
| The **card key** is lost | Every card and reader has to be set up again. The card key is a secret stored in AWS that ties member cards and readers to ARBOR. Removing the AWS setup deletes it immediately, so copy it first (document 2, section 16) |

Document 2 covers each of these in detail.

## Limits of this version

- **Card payments are in test mode.** Staff record payments taken at the front desk, and Stripe's test cards can be tried on a test setup only (on the real site they'd give memberships away). No real card is charged. Taking real card payments means changing the software to accept live Stripe keys, then testing real charges.
- **Card readers only light up.** Steady red means ready, green means allowed, flashing red means refused, and blinking yellow means a fault. They don't unlock doors or switch machines on.
- **The card readers need setting up at the studio.** We built and tested two prototype readers and their gateway (a small Orange Pi computer that connects the readers to the website) on RIT's network. Both have been offline since November 19, so we'll check they power up and connect before handing them over. The move to the studio hasn't been done on the real hardware yet.
- **Moving the readers is its own job.** It means joining them to your network, pointing them at the new site, and updating the smaller reader's software. An AI coding agent can do most of it, with someone to handle the hardware and your router. The instructions are in the hardware guide in the source code (`docs/HARDWARE-GUIDE.md`, "Moving the readers and gateway to the studio"), and before December 12 we'll add your technical contact's sign-in to the gateway and hand over its password. When it's done, have your technical contact show you an allowed tap, a refused tap, and each reader recovering after being unplugged, and keep the private backups, the gateway's power supply and the studio's version of the small reader's software (needed for replacements). Putting the readers back the way they were at RIT is only possible before December 12. Plan how staff check members in by hand if the website or a reader is down. Once the readers work at the studio, have your technical contact make a private backup of the gateway's storage card (with its studio settings, reader secrets and certificate key) and keep it where they can reach it if the gateway ever fails.
- **Waivers and certifications last one year.** The 365-day period is fixed in this version.
- **We've tested the AWS setup once in a real AWS account.** On November 28, 2026 we set it up, updated it, restored it from a backup and removed it again, and fixed the problems we found. Email, payments, your own web address and alarm emails weren't connected in that test, and moving the RIT records wasn't part of it. Before the real launch, do one complete test setup, check that a sign-up email arrives, then delete the test and set up the real site (document 2, section 16).

## Version

ARBOR **{{version}}**, built {{date}}.
