import assert from 'node:assert/strict';
import {randomBytes} from 'node:crypto';
import {before,after,test} from 'node:test';
import {Pool} from 'pg';
import {initializeDemo} from '../../src/scripts/init-demo.js';
import {enqueueNotification,updateNotificationPreferences} from '../../src/notifications/store.js';
import {startNotificationRuntime} from '../../src/notifications/runtime.js';
const database='arbor_'+randomBytes(6).toString('hex')+'_notification_sendgrid_mvc_test';
const admin=new Pool({connectionTimeoutMillis:5000});
const pool=new Pool({database,connectionTimeoutMillis:5000});
let created=false;let userId:number;
before(async()=>{
  if(!process.env.PGHOST || process.env.DATABASE_URL)throw new Error('Use explicit isolated PostgreSQL settings');
  await admin.query(`CREATE DATABASE "${database}"`);created=true;await initializeDemo(pool);
  userId=(await pool.query(`SELECT userid FROM "user" WHERE status='active' ORDER BY userid LIMIT 1`)).rows[0].userid;
});
after(async()=>{await pool.end();if(created)await admin.query(`DROP DATABASE "${database}"`);await admin.end();});
const secretKey='SG.sendgrid-key-never-logged';
const config={provider:'sendgrid' as const,apiKey:secretKey,senderEmail:'sender@example.com',senderName:'Test Studio',replyToEmail:'reply@example.com',
  postalAddress:'1 Test Road',appOrigin:'http://localhost:8080',intervalMs:3600000};
/** One worker tick with SendGrid answering every request with `respond`: where it went, what was sent and what was logged. */
async function tick(respond:()=>Response) {
  const sent:{url:string;authorization:string|null;body:{subject:string}}[]=[];const logged:unknown[][]=[];
  const realFetch=globalThis.fetch;const realError=console.error;
  globalThis.fetch=(async(url:unknown,init?:RequestInit)=>{
    sent.push({url:String(url),authorization:new Headers(init?.headers).get('authorization'),body:JSON.parse(String(init?.body))});
    return respond();
  }) as typeof fetch;
  console.error=(...args:unknown[])=>{logged.push(args);};
  try {await startNotificationRuntime(pool,config).stop();} finally {globalThis.fetch=realFetch;console.error=realError;}
  return {sent,logged,refusals:logged.filter(([message])=>String(message).includes('refused the studio account'))};
}
const outbox=async(key:string)=>(await pool.query('SELECT status,attempts,last_error,provider_message_id FROM app_notification_outbox WHERE dedupe_key=$1',[key])).rows[0];

test('with EMAIL_PROVIDER=sendgrid the worker sends through SendGrid, and a refused account keeps email queued',async()=>{
  await pool.query('DELETE FROM app_notification_outbox');
  await updateNotificationPreferences(pool,userId,{enabled:true,timeZone:'America/New_York'});
  for(const key of ['sg-first','sg-second'])
    await enqueueNotification(pool,{userId,kind:'account_created',dedupeKey:key,payload:{}});
  for(const status of [401,403]) {
    const {sent,logged,refusals}=await tick(()=>new Response(`{"errors":[{"message":"The provided authorization grant is invalid: ${secretKey}"}]}`,{status}));
    assert.equal(sent.length,1,`HTTP ${status}`);
    assert.equal(sent[0]!.url,'https://api.sendgrid.com/v3/mail/send');
    assert.equal(sent[0]!.authorization,`Bearer ${secretKey}`);
    assert.equal((await pool.query(`SELECT COUNT(*)::int n FROM app_notification_outbox WHERE status<>'pending'`)).rows[0].n,0);
    assert.deepEqual((await pool.query(`SELECT attempts FROM app_notification_outbox WHERE last_error='provider_account_rejected'`)).rows,[{attempts:0}]);
    assert.equal(refusals.length,1);
    assert.match(String(refusals[0]![0]),/SendGrid API key/);
    assert.doesNotMatch(String(refusals[0]![0]),/Brevo/);
    assert.deepEqual(refusals[0]![1],{status});
    assert.doesNotMatch(JSON.stringify(logged),new RegExp(`${secretKey}|example\\.com|authorization grant`));
  }
  let id=0;
  const {sent,refusals}=await tick(()=>new Response(null,{status:202,headers:{'x-message-id':`sg-fixed-${++id}`}}));
  assert.equal(refusals.length,0);
  assert.equal(sent.length,2);
  const ids=[(await outbox('sg-first')).provider_message_id,(await outbox('sg-second')).provider_message_id].sort();
  assert.deepEqual(ids,['sg-fixed-1','sg-fixed-2']);
  for(const key of ['sg-first','sg-second']) assert.equal((await outbox(key)).status,'accepted',key);
});

test('an accepted SendGrid send without X-Message-Id is left uncertain, not resent',async()=>{
  await pool.query('DELETE FROM app_notification_outbox');
  await enqueueNotification(pool,{userId,kind:'account_created',dedupeKey:'sg-no-id',payload:{}});
  const first=await tick(()=>new Response(null,{status:202}));
  assert.equal(first.sent.length,1);
  assert.deepEqual(await outbox('sg-no-id'),{status:'uncertain',attempts:1,last_error:'provider_acceptance_unknown',provider_message_id:null});
  const second=await tick(()=>new Response(null,{status:202,headers:{'x-message-id':'never'}}));
  assert.equal(second.sent.length,0);
});
