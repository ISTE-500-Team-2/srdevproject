import assert from 'node:assert/strict';
import { test } from 'node:test';
import { NotificationTransportError, SendGridTransport } from '../src/notifications/transport.js';

const config = {apiKey:'fake-test-key',senderEmail:'studio@example.com',senderName:'Studio',replyToEmail:'reply@example.com'};
const message = {recipientEmail:'member@example.com',subject:'Account created',htmlContent:'<p>Hello</p>',textContent:'Hello'};
const fake = (fn: (url: unknown, init?: RequestInit) => Promise<Response>) => fn as typeof fetch;
const accepted = (id = 'sg-accepted-id') => new Response(null, {status:202,headers:{'x-message-id':id}});

test('SendGrid sends the Mail Send payload and returns X-Message-Id, without following redirects', async () => {
  const transport = new SendGridTransport(config, fake(async (url,init) => {
    assert.equal(url,'https://api.sendgrid.com/v3/mail/send');
    assert.equal(init?.method,'POST');
    assert.equal(init?.redirect,'error');
    const headers = new Headers(init?.headers);
    assert.equal(headers.get('authorization'),'Bearer fake-test-key');
    assert.equal(headers.get('content-type'),'application/json');
    assert.deepEqual(JSON.parse(String(init?.body)),{
      personalizations:[{to:[{email:'member@example.com'}]}],
      from:{email:'studio@example.com',name:'Studio'},
      reply_to:{email:'reply@example.com',name:'Studio'},
      subject:'Account created',
      content:[{type:'text/plain',value:'Hello'},{type:'text/html',value:'<p>Hello</p>'}],
    });
    return accepted();
  }));
  assert.deepEqual(await transport.send(message),{messageId:'sg-accepted-id'});
  const named = new SendGridTransport(config, fake(async (_url,init) => {
    assert.deepEqual(JSON.parse(String(init?.body)).personalizations,[{to:[{email:'member@example.com',name:'Ada'}]}]);
    return accepted();
  }));
  await named.send({...message,recipientName:'Ada'});
});

test('SendGrid forwards signed waiver attachments as base64 files with a type', async () => {
  const content = Buffer.from('Signed by: José\nAccepted terms.','utf8').toString('base64');
  const transport = new SendGridTransport(config, fake(async (_url,init) => {
    const body = JSON.parse(String(init?.body));
    assert.deepEqual(body.attachments,[
      {content,filename:'SIGNED_Jose_Waiver_2030-01-01.txt',type:'text/plain',disposition:'attachment'},
      {content,filename:'other.bin',type:'application/octet-stream',disposition:'attachment'},
    ]);
    assert.equal(Buffer.from(body.attachments[0].content,'base64').toString('utf8'),'Signed by: José\nAccepted terms.');
    return accepted('sg-waiver');
  }));
  assert.deepEqual(await transport.send({...message,attachments:[
    {name:'SIGNED_Jose_Waiver_2030-01-01.txt',content},{name:'other.bin',content}]}),{messageId:'sg-waiver'});
});

test('SendGrid errors classify retry safety and never expose response bodies or fetch errors', async () => {
  // 401 (key) and 403 (permission or unverified sender) refuse the studio's account, not the message.
  for (const [status, classification] of [[400,'permanent'],[401,'account'],[402,'permanent'],[403,'account'],[413,'permanent'],
    [429,'transient'],[500,'ambiguous'],[503,'ambiguous'],[408,'ambiguous']] as const) {
    const transport = new SendGridTransport(config,fake(async () => new Response('secret echoed by provider', {status,headers:{'retry-after':'60'}})));
    await assert.rejects(transport.send(message), (error: unknown) => {
      assert.ok(error instanceof NotificationTransportError);
      assert.equal(error.classification,classification,`HTTP ${status}`);
      assert.ok(!error.message.includes('secret'));
      assert.equal(error.status,status);
      if(status===429) assert.equal(error.retryAfterMs,60_000);
      return true;
    });
  }
  await assert.rejects(new SendGridTransport(config,fake(async () => {throw new Error('private-key')})).send(message), (e:unknown) =>
    e instanceof NotificationTransportError && e.classification==='ambiguous' && !e.message.includes('private-key'));
});

test('an accepted send without a usable X-Message-Id is ambiguous, never resent', async () => {
  for (const respond of [() => new Response(null,{status:202}), () => accepted('   '), () => accepted('x'.repeat(513)),
    () => Response.json({messageId:'body-is-not-the-id'},{status:202})]) {
    await assert.rejects(new SendGridTransport(config,fake(async () => respond())).send(message), (e:unknown) =>
      e instanceof NotificationTransportError && e.classification==='ambiguous' && e.status===202);
  }
});

test('SendGrid timeout is bounded even if injected fetch ignores abort; incomplete config never sends', async () => {
  let signal: AbortSignal | undefined;
  await assert.rejects(new SendGridTransport({...config,timeoutMs:5},fake((_url,init) => {signal=init?.signal ?? undefined;return new Promise(() => {});})).send(message),
    (e:unknown) => e instanceof NotificationTransportError && e.classification==='ambiguous');
  assert.equal(signal?.aborted,true);
  let called = false;
  const never = fake(async () => {called=true;return accepted();});
  for (const bad of [{...config,apiKey:''},{...config,senderName:'Studio\r\nBcc: x@example.com'},{...config,timeoutMs:0}])
    await assert.rejects(new SendGridTransport(bad,never).send(message), (e:unknown) =>
      e instanceof NotificationTransportError && e.classification==='permanent');
  await assert.rejects(new SendGridTransport(config,never).send({...message,subject:'Hi\nBcc: x@example.com'}));
  assert.equal(called,false);
});
