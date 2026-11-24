import assert from 'node:assert/strict';
import { generateKeyPairSync, randomBytes, sign, type KeyObject } from 'node:crypto';
import { before, after, test } from 'node:test';
import { Pool } from 'pg';
import request from 'supertest';
import { createApp } from '../../src/app.js';
import { initializeDemo } from '../../src/scripts/init-demo.js';
import { enqueueNotification, notificationMetrics, updateNotificationPreferences } from '../../src/notifications/store.js';
import { runNotificationBatch } from '../../src/notifications/worker.js';
const database='arbor_'+randomBytes(6).toString('hex')+'_sendgrid_mvc_test';
const admin=new Pool({connectionTimeoutMillis:5000});
const pool=new Pool({database,connectionTimeoutMillis:5000});
// SendGrid holds the private key; the app is only given the public one, as base64 DER.
const sendgrid=generateKeyPairSync('ec',{namedCurve:'prime256v1'});
const publicKey=sendgrid.publicKey.export({format:'der',type:'spki'}).toString('base64');
const brevoToken=randomBytes(32).toString('hex');
const config={jwtKey:randomBytes(32),port:8080,host:'127.0.0.1',secureCookies:false,demoLogin:true,allowedOrigins:[],timeZone:'UTC'};
const app=createApp(pool,{...config,sendgridWebhookPublicKey:publicKey,brevoWebhookToken:brevoToken});
let created=false;let users:number[]=[];
before(async()=>{
  if(!process.env.PGHOST||process.env.DATABASE_URL)throw Error('Isolated PostgreSQL required');
  await admin.query(`CREATE DATABASE "${database}"`);created=true;await initializeDemo(pool);
  users=(await pool.query(`INSERT INTO "user"(firstname,lastname,email,password,phone,status)
    SELECT 'Webhook','Member '||g,'sendgrid-'||g||'@example.invalid','x','0000000000','active' FROM generate_series(1,4) g RETURNING userid`))
    .rows.map(r=>r.userid);
});
after(async()=>{await pool.end();if(created)await admin.query(`DROP DATABASE "${database}"`);await admin.end();});

const now=()=>Math.floor(Date.now()/1000);
/** Signs exactly as SendGrid does: ECDSA P-256 / SHA-256 over the timestamp then the body bytes, DER, base64. */
function post(body:string,{timestamp=String(now()),key=sendgrid.privateKey as KeyObject,signed=body,target=app}={}) {
  const signature=sign('sha256',Buffer.concat([Buffer.from(timestamp),Buffer.from(signed)]),key).toString('base64');
  return request(target).post('/api/webhooks/sendgrid').set('Content-Type','application/json')
    .set('X-Twilio-Email-Event-Webhook-Signature',signature).set('X-Twilio-Email-Event-Webhook-Timestamp',timestamp).send(body);
}
const events=(...items:unknown[])=>JSON.stringify(items);
const sgEvent=(event:string,id:string,extra:object={})=>({email:'member@example.invalid',timestamp:now(),event,
  sg_event_id:randomBytes(8).toString('hex'),sg_message_id:`${id}.filterdrecv-5bd5d4c4b-abcde-1-6560-0.0`,...extra});
const stored=async(id:string)=>(await pool.query(
  'SELECT event_type FROM app_brevo_delivery_event WHERE provider_message_id=$1 ORDER BY event_type',[id])).rows.map(r=>r.event_type);
/** An accepted outbox row, as the worker leaves it after the provider returned `messageId`. */
async function accepted(userId:number,messageId:string,kind='account_created') {
  const dedupeKey=`sendgrid-test:${messageId}`;
  await enqueueNotification(pool,{userId,kind:'account_created',dedupeKey,payload:{}});
  await pool.query(`UPDATE app_notification_outbox SET status='accepted',accepted_at=NOW(),provider_message_id=$2,kind=$3 WHERE dedupe_key=$1`,
    [dedupeKey,messageId,kind]);
}
const enabled=async(userId:number)=>(await pool.query(
  'SELECT COALESCE((SELECT enabled FROM app_notification_preferences WHERE userid=$1),true) AS on',[userId])).rows[0].on;

test('the SendGrid webhook is off until its verification key is set', async()=>{
  const off=createApp(pool,config);
  const res=await post(events(sgEvent('delivered','off-1')),{target:off});
  assert.equal(res.status,503);
  assert.equal(res.body.error.code,'WEBHOOK_DISABLED');
});

test('only requests signed by SendGrid, recently, are accepted', async()=>{
  const body=events(sgEvent('delivered','signed-1'));
  const other=generateKeyPairSync('ec',{namedCurve:'prime256v1'}).privateKey;
  const unsigned=await request(app).post('/api/webhooks/sendgrid').set('Content-Type','application/json').send(body);
  const rejected=[
    unsigned,
    await post(body,{key:other}),
    await post(body,{signed:body.replace('signed-1','signed-2')}),
    await post(body,{timestamp:String(now()-73*60*60)}),
    await post(body,{timestamp:String(now()+60*60)}),
    await request(app).post('/api/webhooks/sendgrid').set('Content-Type','application/json')
      .set('X-Twilio-Email-Event-Webhook-Signature','not base64!').set('X-Twilio-Email-Event-Webhook-Timestamp',String(now())).send(body),
  ];
  for(const res of rejected) {assert.equal(res.status,401);assert.equal(res.body.error.code,'UNAUTHORIZED');}
  assert.deepEqual(await stored('signed-1'),[]);
  // A retry up to a day late is fine; so is a content type other than JSON, because the signature covers the bytes.
  assert.equal((await post(body,{timestamp:String(now()-25*60*60)})).status,200);
  assert.deepEqual(await stored('signed-1'),['delivered']);
  const plain=sgEvent('delivered','signed-3');const text=events(plain);const ts=String(now());
  const signature=sign('sha256',Buffer.concat([Buffer.from(ts),Buffer.from(text)]),sendgrid.privateKey).toString('base64');
  assert.equal((await request(app).post('/api/webhooks/sendgrid').set('Content-Type','text/plain')
    .set('X-Twilio-Email-Event-Webhook-Signature',signature).set('X-Twilio-Email-Event-Webhook-Timestamp',ts).send(text)).status,200);
  assert.deepEqual(await stored('signed-3'),['delivered']);
  // Signed but not an event batch.
  assert.equal((await post('{"event":"delivered"}')).status,400);
  assert.equal((await post('not json')).status,400);
});

test('the webhook is outside browser origin checks and compression', async()=>{
  const res=await post(events(sgEvent('delivered','origin-1'))).set('Origin','https://attacker.example').set('Accept-Encoding','gzip, br');
  assert.equal(res.status,200);
  assert.equal(res.headers['content-encoding'],undefined);
  assert.doesNotMatch(String(res.headers.vary??''),/Accept-Encoding/i);
});

test('events are stored under the same names Brevo uses, deduplicated, and unknown ones ignored', async()=>{
  const delivered=sgEvent('delivered','map-1');
  const res=await post(events(
    sgEvent('processed','map-1'),delivered,delivered,sgEvent('open','map-1'),sgEvent('click','map-1'),
    sgEvent('bounce','map-2',{type:'bounce'}),sgEvent('bounce','map-3',{type:'blocked'}),sgEvent('dropped','map-4'),
    sgEvent('deferred','map-5'),sgEvent('spamreport','map-5'),sgEvent('unsubscribe','map-6'),sgEvent('group_unsubscribe','map-7'),
    sgEvent('group_resubscribe','map-8'),sgEvent('account_status_change','map-8'),sgEvent('made_up','map-8'),
    {event:'delivered',timestamp:now()},'not an event',null));
  assert.equal(res.status,200);
  assert.deepEqual(await stored('map-1'),['click','delivered','opened','request']);
  assert.deepEqual(await stored('map-2'),['hard_bounce']);
  assert.deepEqual(await stored('map-3'),['blocked']);
  assert.deepEqual(await stored('map-4'),['blocked']);
  assert.deepEqual(await stored('map-5'),['deferred','spam']);
  assert.deepEqual(await stored('map-6'),['unsubscribed']);
  assert.deepEqual(await stored('map-7'),['unsubscribed']);
  assert.deepEqual(await stored('map-8'),[]);
  // SendGrid retries a batch it didn't get a 2xx for: the same events are not stored twice.
  assert.equal((await post(events(delivered))).status,200);
  assert.deepEqual(await stored('map-1'),['click','delivered','opened','request']);
});

test('delivered, bounce and unsubscribe events update the store as the Brevo ones do', async()=>{
  const [a,b,c,d]=users as [number,number,number,number];
  for(const userId of users) await updateNotificationPreferences(pool,userId,{enabled:true,timeZone:'America/New_York'});
  const before=await notificationMetrics(pool);
  // The same story through each provider: one delivered, one bounced, one unsubscribed.
  await accepted(a,'<brevo-delivered@relay.example>');await accepted(b,'<brevo-bounced@relay.example>');
  await accepted(c,'<brevo-unsubscribed@relay.example>');
  await accepted(a,'sg-delivered');await accepted(b,'sg-bounced');await accepted(d,'sg-unsubscribed');
  // An email-change link went to an address nobody has confirmed: its unsubscribe isn't the member's.
  await accepted(b,'sg-email-change','email_change_confirmation');
  const ts=now();
  const brevo=(event:string,id:string)=>request(app).post('/api/webhooks/brevo').set('Authorization','Bearer '+brevoToken)
    .send({event,'message-id':`<${id}@relay.example>`,ts_event:ts});
  for(const [event,id] of [['delivered','brevo-delivered'],['hard_bounce','brevo-bounced'],['unsubscribed','brevo-unsubscribed']])
    assert.equal((await brevo(event!,id!)).status,204);
  assert.equal((await post(events(sgEvent('delivered','sg-delivered'),sgEvent('bounce','sg-bounced',{type:'bounce'}),
    sgEvent('unsubscribe','sg-unsubscribed'),sgEvent('group_unsubscribe','sg-email-change')))).status,200);

  const status=async(messageId:string)=>(await pool.query(
    'SELECT event_type FROM app_notification_delivery_status WHERE provider_message_id=$1',[messageId])).rows.map(r=>r.event_type);
  assert.deepEqual(await status('<brevo-delivered@relay.example>'),['delivered']);
  assert.deepEqual(await status('sg-delivered'),['delivered']);
  assert.deepEqual(await status('<brevo-bounced@relay.example>'),['hard_bounce']);
  assert.deepEqual(await status('sg-bounced'),['hard_bounce']);
  assert.deepEqual(await status('<brevo-unsubscribed@relay.example>'),['unsubscribed']);
  assert.deepEqual(await status('sg-unsubscribed'),['unsubscribed']);
  const after=await notificationMetrics(pool);
  assert.equal(after.delivered-before.delivered,2);
  assert.equal(after.delivery_failed-before.delivery_failed,2);
  // Unsubscribing turns all of that member's notifications off, through either provider.
  assert.equal(await enabled(c),false);
  assert.equal(await enabled(d),false);
  assert.equal(await enabled(a),true);
  assert.equal(await enabled(b),true);
});

test('an unsubscribe that arrives before the send is recorded applies once it is', async()=>{
  const userId=users[0]!;
  await updateNotificationPreferences(pool,userId,{enabled:true,timeZone:'America/New_York'});
  assert.equal((await post(events(sgEvent('unsubscribe','sg-early')))).status,200);
  assert.equal(await enabled(userId),true);
  // The worker's own check after acceptance reads the same stored event name.
  await pool.query(`UPDATE app_notification_outbox SET due_at=now()+interval '1 day' WHERE status='pending'`);
  await enqueueNotification(pool,{userId,kind:'account_created',dedupeKey:'sendgrid-test:early',payload:{}});
  await runNotificationBatch(pool,async job=>({messageId:job.dedupeKey==='sendgrid-test:early'?'sg-early':`other-${job.id}`}),{batchSize:50});
  assert.equal((await pool.query(`SELECT status FROM app_notification_outbox WHERE dedupe_key='sendgrid-test:early'`)).rows[0].status,'accepted');
  assert.equal(await enabled(userId),false);
});
