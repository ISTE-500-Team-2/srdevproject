# ARBOR: Start Here

ARBOR is The Crafty Studio's member website and staff workspace. Members buy memberships and day passes, sign waivers, book equipment, rooms and studios, and sign up for classes. Staff manage members, plans, payments, training and check-ins, and every staff change is recorded.

This guide explains what you're receiving, what the studio needs to decide, and the order to do things in.

## What's in this folder

| Document | For | What it covers |
|---|---|---|
| **1 Start Here** (this guide) | The studio | What you're receiving, decisions, the order of steps, costs, limitations |
| **2 Setting Up ARBOR on AWS** | Whoever sets up the website | Putting ARBOR on the studio's own Amazon Web Services account, releasing updates, backups and recovery |
| **3 ARBOR Database Overview** | The studio and whoever runs the website | What information ARBOR keeps and how it's protected |
| **{{package}}** | Whoever sets up the website | The complete ARBOR source code, version **{{version}}** |

The source code file can be checked for damage in transit. Its SHA-256 checksum is:

`{{sha256}}`

## Where ARBOR runs today

During the course, ARBOR ran on a server at RIT so the team could build and test it. The team loses access to that server when the course ends, so ARBOR needs a new home before then. The team planned from the start for that home to be the studio's own Amazon Web Services (AWS) account, and document 2 sets it up there.

## Who should do the setup

We recommend having an **AI coding agent** do the setup (for example Claude Code), run by someone comfortable at a computer. Setup is built to be run this way: the agent runs the technical steps and stops whenever a person needs to act or decide. A technician can follow the manual steps in document 2 instead.

Either way, the studio owns every account. Nobody, human or AI, needs the owner's own passwords; document 2 explains how to give limited access instead.

## What the studio needs to do

| When | Step | Time |
|---|---|---|
| First | Open an AWS account for the studio, turn on two-step sign-in (MFA), and set a monthly budget alert | 20 minutes |
| First | Decide whether to **start fresh** or **keep the records** from RIT's server (members, memberships, payments, waivers, check-ins). Those records include the team's test and demonstration accounts, so agree with the team which are real. Keeping them must happen before the course ends | A conversation |
| First | Choose the address emails come from, ideally one at the studio's own web domain. Someone at the studio must be able to read that mailbox | A decision |
| First | Choose the web address: a new address under the studio's website, or Amazon's own address to start with | A decision |
| During setup | Give an AI agent limited access to AWS (document 2, section 2). A technician working by hand needs an administrator sign-in of their own, not the owner's | 10 minutes |
| During setup | Open an email account with **Brevo** (free for up to 300 emails a day) or SendGrid (paid after a trial). New members confirm their email address before they can sign in, so sign-up doesn't work until email does | 30 minutes |
| During setup | Optional: open a **Stripe** account for card payments (see limitations below) | 20 minutes |
| After setup | The owner signs up on the new site; the person setting it up makes that account the administrator. If the records from RIT's server are kept, the team instead gives the owner's account the administrator role before the move, and the owner switches off the team's accounts afterwards. The owner then gives staff their roles | 10 minutes |
| Before inviting members | Review the starting prices, plans, policies and waiver wording. They are starting values from the project, such as a Monthly membership at $95 and a Day pass at $25, and only the studio can approve them | An afternoon |

Passwords and keys are never sent by email or chat. If you keep the records from RIT's server, the team hands over the records file and the card key privately.

## What it costs

About **$55 a month** at Amazon's current prices with the recommended setup, plus a few cents for each update. A second standby copy of the database adds about $14 a month. Check Amazon's pricing calculator before committing; the budget alert from the first step warns you early.

## Keeping it running

| If | What happens |
|---|---|
| The web server fails | AWS replaces it automatically |
| An update causes a problem | The previous version can be restored with one command; member records stay as they are |
| Records are lost or damaged | The database is backed up every day, and the last 14 days can be restored to any minute. A backup is also taken before every update that changes the database |
| The **card key** is lost | Every card and reader must be set up again. The card key is a secret stored in AWS that links member cards and readers to ARBOR. Removing the AWS setup deletes it at once, so copy it first (document 2, section 16) |

Document 2 covers each of these in detail.

## What this version doesn't do

- **Card payments are in test mode.** Payments can be tried with Stripe's test cards, and payments taken at the front desk can be recorded, but no real card is charged. Taking real card payments needs a further software change and a review.
- **Card readers show green or red only.** They don't unlock doors or switch machines on.
- **The card readers need setting up at the studio.** Two prototype readers and their gateway (a small Orange Pi computer) were built and tested on RIT's network. Moving them means connecting them to the studio's network and to the new site, and updating the smaller reader's built-in software so it can find the gateway there. Tools for each step and the instructions are inside the source code (`docs/HARDWARE-GUIDE.md`, "Moving the readers and gateway to the studio"). An AI coding agent can do most of it, with a reader plugged into a computer and someone to handle the hardware and the studio's router. The team hands over the gateway's sign-in key with the hardware. Both readers have been offline since November 19 and need checking first.
- **Waivers and certifications last one year.** The 365-day period is fixed in this version.
- **The AWS setup has been tested once in a real AWS account, without email, payments, the studio's own web address or alarm emails.** On November 28, 2026 it was set up, updated, restored from a backup and removed again, and the problems found were fixed. Those weren't connected in that test. Before the real launch, do one complete test setup, check that a sign-up email arrives, then delete the test and set up the real site (document 2, section 16).

## Version

ARBOR **{{version}}**, built {{date}}.
