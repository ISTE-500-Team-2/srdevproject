# ARBOR: Start Here

ARBOR is your studio's member website and staff workspace. Members see your memberships and day passes (bought at the front desk for now; see the limits below), sign waivers, book equipment, rooms and studios, and sign up for classes. Staff manage members, plans, payments, training and check-ins, and every staff change is logged.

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

### Before December 12, 2026

These need our team or RIT's server, so they can't wait.

1. **Open the AWS account** (20 minutes, then a day or two of waiting). At aws.amazon.com, open a new account for the studio, used only for ARBOR. You'll need a credit or debit card and a phone. Choose the **paid plan**: the free plan closes the account after six months. Turn on two-step sign-in (AWS calls it MFA) and set a monthly budget alert of about $75. Do this a few days early, because AWS sometimes takes a day or two to unlock a new account for building websites.
2. **Name who will look after the website.** This is a technician, or someone comfortable running an AI coding agent for you. They do the setup, the monthly updates and anything that breaks, so budget for their time or the agent's subscription. Name them well before December 12: they send us their SSH public key (a file their computer makes), and we add it to the gateway while we can still reach it.
3. **Decide whether to start fresh or keep the records** from RIT's server (members, memberships, payments, waivers, check-ins). You can't switch later without rebuilding the site, and after December 12 we can't reach the server. If you haven't decided by then, take the export anyway (step 4): you can still start fresh and delete the file, but you can't get the records later.
   - **Keeping the records** keeps members' accounts, passwords and cards. Nothing changed at RIT after the export comes across. The records include our test and demonstration accounts, so we'll go through which ones are real with you.
   - **Starting fresh** means members sign up again and every card is enrolled again. Your technical contact also adds your rooms from a list you give them (each room's name, where it is, and how many people it holds), because there's no screen for adding rooms. Studios are a fixed list of eight; adding or renaming one is also their job.
4. **If you keep the records** (5 minutes, plus a conversation):
   - Sign up on the RIT site (https://collaboratory.webdev.gccis.rit.edu), confirm your email and sign in, then tell us. We make that account the administrator before the export; check you can open the staff workspace.
   - Agree with us on the time of the final export, before December 12.
   - **Clearing our test bookings and payments (our job, at RIT, before the final export).** You only agree with us which access and bookings to end or replace, and tell any real members affected how to book again. Never pay back a Stripe test charge with real money. What we do:
     - cancel the future studio rentals and class registrations of every test account: for test accounts with the Staff, Instructor or Administrator role, the team member who owns each one cancels its studio rentals from that account itself (an account that is only Instructor also withdraws from classes there; Staff and Administrator accounts don't show the member class view, so we clear their class registrations directly); we sort out restricted accounts, and check every affected seat and rental slot is free (on the new site these can't be cancelled);
     - cancel every future rental set up for Stripe test-card payment, paid or not, including holds and real members' bookings (on the new site these can't be cancelled either);
     - have each open machine-booking checkout cancelled (**Cancel checkout**) while Stripe test payments still work, and check the slot is free;
     - stop the test renewals of memberships and passes paid with Stripe test cards, and resolve their open checkouts;
     - in the practice copy, with Stripe off, check that staff can sell replacement access for the dates needed, and clear any remaining billing blocks while the RIT site is still there.
   - Before we stop the RIT site for the final export, we also finish the reader checks in step 8, because they need the RIT site running.
   - About a week before the final export, your technical contact loads a practice export into a test setup on AWS, with email off, and checks the records. You approve this first: members' passwords work on that copy and it's on the internet, so its address stays private, it's checked the same day, and your contact deletes it and its backups straight after. Compare the practice copy's reports with your own records: if our test history spoils your totals, decide before the final export whether to keep the records after all. That needs the AWS account (step 1), your technical contact (step 2) and their own AWS administrator sign-in, so make that for them first (see *While the website is set up*, step 1). Moving the records has only been tried on a stand-in database so far, and once December 12 passes we can't export again.
5. **Tell members and staff about the move.** Either way, tell them when bookings, payments and check-ins on the RIT site stop and what to do while the site is moving, and send them the new address once the real site is up and you've checked it. If you start fresh, also tell them which existing bookings and passes you'll honor and how staff will keep track of them.
6. **Choose the email addresses.** Choose the address emails come from; someone at the studio needs to read that mailbox. Use an address at a domain you own, and have the login for wherever that domain's settings (DNS) are managed. With a Yahoo or Gmail address, Brevo has to send from an address of its own on your behalf, and more messages land in spam. Also choose an address for outage alarms. Also give your technical contact the email address and phone number members should use to reach the studio (shown on each member's profile page), and confirm the postal address printed at the foot of every email (filled in as 1449 Wiseburg Road, White Hall, Maryland 21161).
7. **Choose the web address.** Either a new address on your own domain (such as arbor.yourstudio.com), which needs the same DNS login, or, to start with, the address AWS provides. Changing it later means updating the email, Stripe and reader settings too.
8. **Collect the readers and gateway from us.** We'll agree with you how and when they're delivered. Before they leave RIT, ask us to confirm that we have:
   - backed up the gateway's settings and both readers;
   - updated the big reader and the gateway's setup software, and tested pairing and a tap on the small reader;
   - handed over the gateway's password privately, and shown it working at the gateway's own screen and keyboard (in case the SSH key doesn't work at the studio);
   - packed the gateway's power supply, an Ethernet cable and both USB cables.

Passwords and keys never go by email or chat. If you keep the records, we'll hand over the records file and the card key privately.

### While the website is set up

1. **Give the setup person an administrator sign-in** (10 minutes). Make one for whoever does the setup (document 2, section 4); don't share your own.
   - Keep it, with two-step sign-in on, for as long as that person looks after the website. They need it to make a new key for each monthly update, for the reader move, and when an alarm arrives. With an AI agent, they also use it to give the agent limited access, practice a backup restore and delete the test setup.
   - When they stop looking after the website, delete it. Also have them hand over the gateway's private backup and password, and have the next contact remove their SSH key from the gateway. If you delete it earlier, you'll have to sign in to AWS yourself and make them a new one each time (document 2, section 4).
   - When setup finishes, delete the agent's access key (document 2, section 2). If the reader move comes straight after, delete it once the readers are signed off instead; for a later move, your technical contact makes a new one.
2. **Open an email account** with **Brevo** (free for up to 300 emails a day) or SendGrid (paid after a trial) (30 minutes). New members confirm their email address before they can sign in, so sign-up doesn't work until email does.
3. **Optional: open a Stripe account** to try card payments in test mode on the test setup (20 minutes). Leave Stripe off the real site: with test keys there, anyone could "pay" with a test card number and get a real membership.
4. **Do one complete test setup first** (an afternoon). Check that a sign-up email arrives and practice restoring a backup, then delete the test and set up the real site (document 2, section 16). If you also practice loading the RIT records, keep email off on that copy. Deleting the test removes its email settings and keys, so the real site's email is set up again (document 2, section 9) before anyone can confirm an account. On the real site, emails still waiting from RIT are reviewed and cancelled before email goes on (document 2, sections 7 and 16).

### Once the website is up

1. **Confirm the alarm emails** (5 minutes). Click **Confirm subscription** in the email AWS sends to the alarm address; do it within 48 hours, because the link expires and no outage alarms arrive until you do. If you miss it, ask whoever set the site up to send it again (document 2, section 2). Keep the settings file whoever set it up hands you (document 2, section 2).
2. **Get your administrator account.** Once email works, sign up on the new site; whoever set it up makes your account the administrator. Sign out and back in. If you kept the records, you already have an administrator account from RIT instead.
3. **If you kept the records, clear out our test accounts** (30 minutes), in this order:
   - Cancel their future bookings:
     - **Machines and rooms:** under **Reservations** (room bookings are under **List**; the opening schedule shows machines only).
     - **Class registrations:** open the member's record, choose **View as** followed by their first name (which acts as that member), open **Classes**, select **Withdraw**, then choose **Back to workspace** before the next record. Don't use the cancel button under **Classes** in the staff workspace for these: it cancels the whole session for everyone.
     - **Test class sessions:** then look under **Classes** for any future session we scheduled for testing, and cancel each of those there; for them, cancelling the whole session is what you want.
     - **Studio rentals:** find the renter under **Members**, choose **View as** followed by their first name, open **Studios**, cancel it under **Your rentals**, then choose **Back to workspace**. If the rental then shows under **Studios** as a refund to record, choose **Record refund** and enter *test booking* as the reference; no money is owed.
   - Then close each account: **Members**, open the account, **Account status → Change → Closed**, give a reason and select **Save status**. Close our team's own accounts too, including the administrator ones; until you do, we can still sign in to your site and see members' records.
4. **Give your staff their roles** (10 minutes). Each person signs up and confirms their email first. Then in the staff workspace go to **Members**, open them, next to **Roles** choose **Change**, select their roles and the primary one, give a reason and choose **Save roles**.
   - Front-desk workers get **Staff**. Staff can change plans and prices under **Billing → Plans**, each certification's training fee and requirements under **Certifications & waivers → Certifications**, and can revoke a member's training, so give it only to people you trust with prices.
   - Only an **Administrator** can change anyone's roles, change studio rates and policies, take unsafe equipment out of service, add or edit machines, publish waivers and the terms of service, send password-reset emails and service notices, sell to, check in, enroll or revoke a card for, or change anything on a Staff or Administrator account, and add, set up or switch back on a card reader (staff can enroll cards and switch a reader off). Give that role to anyone besides you who should do those. Staff and Administrator accounts see only the staff schedule under **Classes**, so anyone with those roles who wants to take a class needs a separate member account.
   - Teachers get **Instructor**. An account with that role can't book machines, rooms or studios, so a teacher who also books needs a separate member account. The same block applies in the staff workspace: an account with Instructor can't make, move or cancel members' bookings, even if it's also Staff or Administrator, so a front-desk worker who also teaches needs two accounts with different email addresses, one with Staff and one with Instructor. Don't add it to your own administrator account (you can't change your own roles anyway). If you teach yourself, sign up a second account with a different email address, give it the Instructor role, and pick it as the instructor when you schedule; you can still record attendance from your administrator account.
5. **Plan for an emergency.** Decide who can approve and carry out an emergency restore of the website. A restore needs administrator access in AWS, so make sure that person can get it quickly and knows where the source package and settings file are kept. Keep the source package of every release whose backups you keep: an older backup can only be restored with the release it was taken under.

### Before inviting members

1. **Review the starting values** (an afternoon). Check the prices, plans, policies and waiver wording in the staff workspace: **Billing → Plans** for plans and prices, **Certifications & waivers** for waivers and training, and **Classes**, **Equipment** and **Studios** for what can be booked. They're values we used during the project, such as a Monthly membership at $95 and a Day pass at $25, and only you can approve them. Before removing anything, tell your technical contact which machine the small reader should serve, so they can check its assignment and test it with a member who has a current booking on that machine. Under **Equipment**, remove every machine you don't have (open it, **Edit equipment**, **Remove equipment**, after cancelling or moving its upcoming bookings under **Reservations**), and check the names, locations, rates and training requirements of the ones you keep. Taking a machine out of service later doesn't cancel its bookings either: check **Reservations** for upcoming ones on it, cancel or move them, and tell those members.
2. **Replace the terms of service and review the equipment waiver** (an hour, plus your lawyer). Every member has to sign it before they can check in, get a day pass, or book a machine marked as needing a waiver (for those, both signatures have to stay valid through the booking), and it's already switched on. It still has a note to have a lawyer review it, a contact address to check, and wording about automatic card renewal that doesn't apply yet.
   - Tell your lawyer first: the wording has to be plain text of no more than 16,000 characters (the current terms are about 10,300).
   - Under **Certifications & waivers → Waivers & policies**, choose **Publish new version** on the terms of service and put in your wording.
   - Check **New version** and **Takes effect** (tomorrow morning unless you change it), fill in **Approval reference** and **Reason for the change log**, and select **Publish version**. Members who signed the old one are asked to sign the new one.
   - The Specialized Equipment waiver (your Word file, also in the source package as `docs/assets/Waiver Language2.docx`, and already published if you kept the RIT records) also has a note in section 9 to have a lawyer review it, and the same 16,000-character plain-text limit. Have your lawyer review it too; if you kept the records, replace it the same way with **Publish new version**.
   - Don't invite members until your version has taken effect, and check that a test member sees the new wording.
3. **On a fresh database, make things bookable** (an hour):
   - **Studios:** set and confirm each one's rate and cancellation policy under **Studios**. Only members with an active monthly membership can rent one. To test a rental, use a test member who has signed the current terms and been given a monthly membership that has already started; on the real site, cancel the test hold afterwards.
   - **Equipment waiver:** a fresh database has none, and the lathes and CNCs can't be booked without one. Under **Waivers & policies**, choose **New waiver**, then **Upload document**, and load your lawyer-reviewed Specialized Equipment waiver (starting from your Word file, also in the source package as `docs/assets/Waiver Language2.docx`, with the review note in section 9 removed). Check the wording it reads in, name it (for example *Specialized Equipment*), set **Required for** to **Equipment marked as requiring a waiver**, check **New version** and **Takes effect**, fill in **Approval reference** and **Reason for the change log**, and select **Publish version**.
   - **Training:** the lathes and CNCs also need training recorded on each member's record (see *At the front desk*).
   - **Check it:** once both waivers have taken effect, sign in as a test member and sign both. Then give that member a membership or day pass covering the booking (see *At the front desk*), record their training, and check they can book a machine.
4. **To offer classes** (an hour). On a fresh database, classes start out as descriptions only; if you kept the records, first cancel any session left from our testing (see *clear out our test accounts* above).
   - For certification training, first check **One-time training fee ($)** for each certification under **Certifications & waivers → Certifications**: a fresh database starts each at $20, so change it to your price (0 for free training). If it's left blank, first-time members can't enroll. Schedule at least the certification's required training time.
   - Have your rooms added and your teachers given the Instructor role, then schedule real sessions under **Classes** and try enrolling with a member account before you advertise dates.
   - A member can only enroll with a membership or day pass that covers the class time, on top of any class fee. Sell class-only visitors a day pass for that date at the front desk first, and say so when you advertise.
   - ARBOR charges a fee only for certification training; collect and track any workshop fee yourself.
5. **If members under 18 will use the studio** (15 minutes). Each needs their own account (with an email address different from the adult's) and a sponsoring adult linked to it. Have staff try it once before opening.
   - **Changing sponsors:** a minor's bookings and class registrations stay tied to the sponsor recorded when they were made, so before changing a sponsor, check the minor's upcoming bookings and registrations and rearrange any that need it. Check the minor out first, then on their member record choose **Change** next to **Sponsoring adult** and save the new sponsor; check the new adult in before checking the minor back in.
   - **The minor's own access:** the minor also needs their own membership or day pass and their own signature on the current terms.
   - **Linking:** either the adult sends a request from their own profile, entering the minor's account email and date of birth, and the minor accepts it on their home page after signing in; or staff open the minor under **Members**, choose **Link one** next to **Sponsoring adult**, pick the **Adult account**, confirm in person that the adult agrees, enter a reason and choose **Save sponsoring adult**. Both accounts need a date of birth on file; staff add any that are missing first.
   - **Classes:** for the minor to enroll, the adult needs an active account with their date of birth on file.
   - **Visits and bookings:** for check-in and machine, room or studio bookings, the adult also needs a current membership or day pass and the current terms signed, has to check in first, and has to stay in the same building. Checking the adult out also checks out the minors with them.

### Before the readers move

Decide where each reader goes. At RIT, the big reader checked members in at the building entrance, and the small one sat at one machine (the 3D printer Rachel) and showed green only for a member with a booking on that machine at that time. Then have these ready:

- a Wi-Fi network the readers can join: 2.4 GHz with a password (a 5 GHz-only network, a guest network with a sign-in page, or one that asks for a username won't work). The readers and gateway must be on the same network and able to reach each other (guest or device isolation switched off for them), with access to the internet for the time;
- the login to your router, to give each device a fixed address;
- a power outlet and an Ethernet port near the gateway (or good Wi-Fi there);
- a screen with an HDMI cable and a USB keyboard for the gateway, in case the key sign-in doesn't work or it will use Wi-Fi;
- a power outlet near each reader, with a USB charger, and good Wi-Fi where each reader will be mounted;
- a Mac or Linux computer for the move;
- cards or fobs for members (any ISO 14443A card, such as MIFARE or NTAG).

You'll type the Wi-Fi password into the setup yourself; nobody needs it in a message.

## At the front desk

Card payments are in test mode, so staff take real payments outside ARBOR and record them:

- **Accounts:** every customer needs their own account first: they sign up on the website with their own email address (sign-up asks for their date of birth and a phone number) and confirm it by opening the confirmation email within 24 hours and entering the password they chose. Until then they don't appear under **Members**. Staff can't create an account for someone, and two people (a parent and a child, for example) can't share one email address.
- **Memberships and day passes:** the member signs the current terms of service in their own account first; ARBOR won't issue a day pass until they have, and a membership sold before they sign won't let them check in. Then open the member under **Members**, choose **Sell or record a payment**, pick the **Access plan** and the start time or pass date, and wait for the member's price to show before taking the money. Enter the payment method and a reason, and choose **Record payment and issue access**. A membership sold this way doesn't renew by itself; when it's about to end, the member's record offers **Renew**.
- **Studio rentals:** each rental lasts one calendar month, and the member's monthly membership has to be active when they place the hold; they give staff the booking reference shown under **Your rentals**. With card payments off, a studio can in practice only be booked while the member is at the desk (or paying staff some other way within 30 minutes): a rental the member chooses to pay for at the front desk is held for 30 minutes. Check the time left on the hold before taking the money, then record it under **Studios** (**Record payment**, with the receipt number) before the hold ends. If the hold lapses after you've taken payment, use that receipt only if the member books the same rental again at the same price; otherwise give the money back. Once it lapses the payment can't be recorded, so check the studio is still free and have the member book again.
- **Machine bookings and training classes** with a fee are confirmed straight away and show as **Pending** under **Billing → Payments**. Decide when staff collect the fee: a confirmed booking or enrollment can still be unpaid. Take the money at the desk, then on the payment's row choose **Update**, set **New status** to **Paid at the desk**, fill in the method and reason, and choose **Save**.
- **Cancelling a class session:** if the studio cancels a session, first open its **Roster** under **Classes** and note whom to contact, then open the session's menu (the three dots), choose **Cancel class…** (only possible before its start time), enter a reason, and press and hold **Hold to cancel class**; ARBOR doesn't email anyone; contact everyone on the roster yourself and refund any fees already paid. If the start time has passed, contact the roster yourself, mark unpaid fees **Void (no longer owed)** under **Billing → Payments**, and record any refunds there.
- **Training:** the lathes and CNCs also need training on each member's record. An administrator records it under **Certifications & waivers → Certifications → Member training records**; someone with the Instructor role does the same from **Manage training records** on their own Certifications & waivers page. The Staff role alone can't record training, and nobody can record their own.
  - When a training class runs, its instructor or an administrator records attendance once it has started. Attendance doesn't put the training on the member's record.
  - After the class, open **Member training records** and, for each person who attended, choose **Record training** (or **Renew** for a current record, **Record new training** for a lapsed one).
  - Under **Training source** choose **Equipment training** or **External training verified in person**, and enter the actual training date and time, the completed minutes (at least the certification's required minutes), a verification reference and a reason, confirm you ran or checked it in person, and choose **Approve training**.
- **Opening hours:** ARBOR doesn't know your opening hours or closed days: members can book a machine or room for any hour of any day, for up to 24 hours. Put your hours in your terms of service and tell members; staff cancel out-of-hours bookings under **Reservations**.
- **Cancellations:**
  - **Classes:** members can withdraw until the class starts. An unpaid class fee is then dropped; a paid one stays, so if your policy refunds it, give it back and mark it **Refunded at the desk** under **Billing → Payments**. A member with an unpaid training fee can't register for another class for that certification, so after a no-show mark the fee **Void (no longer owed)**.
  - **Machines and rooms:** members can cancel online up to 24 hours ahead; after that, staff cancel under **Reservations** while the booking is still active. Room bookings are under **List** there (or search the member's name); the opening schedule shows machines only. Staff can also book a machine for a member (**New reservation**); a room booking can only be cancelled there, so to change one, cancel it and have the member book the new time.
- **Refunds:** give money back the same way it was paid.
  - **Studio rentals:** the renter cancels it under **Studios → Your rentals** (or staff do it with **View as** on the member's record; a staff, instructor or administrator renter cancels from their own account, and if the renter's account is restricted, ask your technical contact). Refund only the amount ARBOR shows: **Full refund before start** applies only before the start date, and **No refunds** returns nothing. Then choose **Record refund** under **Studios** and enter the refund reference.
  - **Day passes cancelled by the member:** members can cancel a pass up to 3 days before its date. If they paid at the desk, ARBOR tells them to ask staff for the refund but doesn't record one: give the money back and mark the payment **Refunded at the desk**. The pass is already cancelled.
  - **Other desk payments:** give the money back and mark the payment **Refunded at the desk** under **Billing → Payments**. Changing a payment doesn't change what it paid for, so if the booking or access is still active and should end, end it separately: cancel a booking under **Reservations**; for a membership or day pass, open the member under **Members**, choose **Change membership access** (or **Change status** on a day pass) and select **End access now**.
- **Cards:** under **Reader access → Member cards**, find the member and choose a switched-on reader under **Reader for this scan**, at a quiet moment (while the scan runs, that reader doesn't let other members in). Select **Start card scan**, tap the card, fill in **Card label** and **Assignment reason**, and select **Assign card** before the scan expires.
- **Lost cards:** under **Reader access → Member cards**, find the card, select **Revoke** followed by its label, enter a reason (such as *Card reported lost*) and confirm; then enroll a replacement for the same member.
- **Check-in:** until the readers work at the studio, or whenever one is down, staff check members in themselves. Open the member under **Members** and choose **Check in**. The same rules apply as at a reader: an active account, a membership or day pass valid now, and the current terms signed. That includes staff, teachers and you: before any of you check in or tap a card, sign the terms and have an administrator give your account a membership (choose **Waived (zero amount)** if you don't charge staff). Plan what staff do if the website itself is down.
- **Check-out:** a tap at the entrance reader starts a visit but never ends it, so even when the readers work, members check out on their home page when they leave, or staff use **Check out** on their member record.

## What it costs

About **$55 a month** at Amazon's current prices with the recommended setup, plus a few cents for each update. Check Amazon's pricing calculator before you commit; the budget alert from step 1 will warn you early, but it only emails you and doesn't stop charges.

- **Optional:** a second standby copy of the database adds about $14 a month. It takes over if the main database fails; the website itself still runs on one server, so it can be offline for a few minutes while AWS replaces it.
- **Not included:** your technical contact or AI agent, SendGrid if you choose it over Brevo (about $20 a month after its trial), backups kept from before updates or made by hand (about $2 a month each until someone deletes them), the test setup (a few dollars) and any domain registration.
- **Before February 28, 2029:** the database software has to be moved to a newer version (a developer's job, document 2, section 14), or AWS starts charging about $146 a month more for it (about $292 with the standby copy).

## Keeping it running

| If | What happens |
|---|---|
| The web server fails | AWS replaces it automatically |
| An update causes a problem | Your technical contact can switch back to the previous release with one command. Database changes from the update stay applied; if recovery also needs a database restore, agree first how to handle bookings and payments made after that backup |
| Records are lost or damaged | The database is backed up every day, and you can restore it to any minute in the last 14 days. A backup is also taken before every update that changes the database |
| Something stops working, or an alarm email arrives | Whoever runs the website checks it with `npm run aws -- status` and `npm run aws -- server logs 200`, then document 2, section 15. Our team isn't on call after the handoff, so name your own technical contact (a person, or someone who runs an AI agent for you) before you launch. Those commands need an AWS access key: if the agent's key was deleted, your technical contact makes a temporary one, or checks the alarms and app logs in the AWS console with their administrator sign-in |
| A reader blinks yellow or stops reading | First check the gateway (the small Orange Pi computer, which has to stay on all the time) is plugged in and the studio Wi-Fi is working. Then unplug the reader for 5 seconds. If that doesn't fix it, your technical contact follows the hardware guide's troubleshooting section. Readers refuse every card while the website or the studio's internet is down |
| You want a bug fixed, a feature added (such as live card payments), or ARBOR's own software brought up to date | That needs a developer you hire. The source package is everything they need. Monthly updates patch the server only, so plan a developer visit about once a year |
| The **card key** is lost | Every card and reader has to be set up again. The card key is a secret stored in AWS that ties member cards and readers to ARBOR; database backups don't include it. At launch, have your technical contact save a copy in the studio's private recovery files, apart from the database backups, and keep it for as long as you keep backups. Removing the AWS setup deletes it immediately, so copy it first (document 2, section 16) |

Document 2 covers each of these in detail.

## Limits of this version

- **Card payments are in test mode.** No real card is charged; staff take payments at the front desk (see *At the front desk*). Stripe's test cards can be tried on a test setup only: on the real site they'd give memberships away. Taking real card payments means changing the software to accept live Stripe keys, then testing real charges.
- **Card readers only light up.** Steady red means ready, green means allowed, flashing red means refused, and blinking yellow means a fault. They don't unlock doors or switch machines on.
- **The card readers need setting up at the studio.** We built and tested two prototype readers and their gateway (a small Orange Pi computer that connects the readers to the website) on RIT's network. Both have been offline since November 19, so we'll check they power up and connect before handing them over. The move to the studio hasn't been done on the real hardware yet.
- **Moving the readers is its own job.** It means joining them to your network, pointing them at the new site, and updating the smaller reader's software. An AI coding agent can do most of it, with someone to handle the hardware and your router. The instructions are in the hardware guide in the source code (`docs/HARDWARE-GUIDE.md`, "Moving the readers and gateway to the studio"). Putting the readers back the way they were at RIT is only possible before December 12. When the move is done:
  - have your technical contact show you an allowed tap, a refused tap, and each reader recovering after being unplugged;
  - keep the private backups, the gateway's power supply and the studio's version of the small reader's software (needed for replacements);
  - have your technical contact make a private backup of the gateway's storage card (with its studio settings, reader secrets and certificate key) and keep it where they can reach it if the gateway ever fails.
- **Waivers and certifications last one year.** The 365-day period is fixed in this version.
- **Some booking and cancellation rules are fixed.** Members can cancel a day pass from their own account up to 3 days before its date, and a desk-issued membership before it starts (it then never starts) or while it's running (it then ends on its end date or 30 days after cancelling, whichever comes first); staff handle any refund separately. Classes hold at most 15 people. Machines and rooms are booked in whole hours. A machine needs 15 minutes between any two bookings, even by different members; a room needs 15 minutes between the same member's bookings. Make sure your terms of service don't promise anything different.
- **We've tested the AWS setup once in a real AWS account.** On November 28, 2026 we set it up, updated it, restored it from a backup and removed it again, and fixed the problems we found. Email, payments, your own web address and alarm emails weren't connected in that test, and moving the RIT records wasn't part of it. Before the real launch, do one complete test setup, check that a sign-up email arrives, then delete the test and set up the real site (document 2, section 16).

## Version

ARBOR **{{version}}**, built {{date}}.
