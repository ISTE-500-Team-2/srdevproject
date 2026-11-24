import { test } from 'node:test';
import assert from 'node:assert/strict';
import { makeEnv,frontendEnv,assertFree,assertNodeVersion,viteArgs,devDatabase } from './dev.mjs';
import { createServer } from 'node:net';
test('demo cannot inherit real sending or shared DB settings',()=>{
 const env=makeEnv({DATABASE_URL:'shared',PGSERVICE:'shared',EMAIL_ENABLED:'true',BREVO_API_KEY:'secret',ENABLE_DEMO_LOGIN:'false'}, {},false);
 assert.equal(env.EMAIL_ENABLED,'false');assert.equal(env.ENABLE_DEMO_LOGIN,'true');assert.equal(env.BREVO_API_KEY,undefined);assert.equal(env.DATABASE_URL,undefined);assert.equal(env.PGSERVICE,undefined);assert.equal(env.PGPORT,'25434');
});
test('email mode needs an explicit local key and isolates its queue',()=>{
 assert.throws(()=>makeEnv({BREVO_API_KEY:'inherited'}, {},true),/root .env.local/);
 const env=makeEnv({}, {BREVO_API_KEY:'local-test-key',PGHOST:'remote',APP_ORIGIN:'http://wrong'},true);
 assert.equal(env.BREVO_API_KEY,'local-test-key');assert.equal(env.EMAIL_ENABLED,'true');assert.equal(env.ENABLE_DEMO_LOGIN,'false');assert.equal(env.PGPORT,'25435');assert.equal(env.PGHOST,'127.0.0.1');assert.equal(env.APP_ORIGIN,'http://localhost:5173');
});
test('email mode can use SendGrid with its own local key',()=>{
 assert.throws(()=>makeEnv({SENDGRID_API_KEY:'inherited'}, {EMAIL_PROVIDER:'sendgrid',BREVO_API_KEY:'brevo-key'},true),/Add SENDGRID_API_KEY/);
 const env=makeEnv({SENDGRID_API_KEY:'inherited'}, {EMAIL_PROVIDER:'sendgrid',SENDGRID_API_KEY:'local-sendgrid-key'},true);
 assert.equal(env.EMAIL_PROVIDER,'sendgrid');assert.equal(env.SENDGRID_API_KEY,'local-sendgrid-key');
 assert.equal(makeEnv({SENDGRID_API_KEY:'inherited',EMAIL_PROVIDER:'sendgrid'}, {},false).SENDGRID_API_KEY,undefined);
});
test('frontend does not receive backend secrets',()=>{
 const env=frontendEnv({PATH:'ok',BREVO_API_KEY:'secret',SENDGRID_API_KEY:'secret',SENDGRID_WEBHOOK_PUBLIC_KEY:'key',PGPASSWORD:'secret',JWT_SECRET:'secret',DATABASE_URL:'secret',STRIPE_TEST_SECRET_KEY:'secret',STRIPE_STUDIO_WEBHOOK_SECRET:'secret'});
 assert.deepEqual(env,{PATH:'ok',NODE_ENV:'development'});
});
test('busy ports fail instead of silently selecting another URL',async()=>{
 const s=createServer();await new Promise(r=>s.listen(0,'127.0.0.1',r));
 try{await assert.rejects(assertFree(s.address().port),/already in use/);}finally{await new Promise(r=>s.close(r));}
});

test('launcher enforces the patched Node 24 security floor',()=>{
 for(const version of ['22.18.0','24.0.0','24.14.9','24.21.0','24.22.0','25.0.0','26.0.0','24.22','24.22.NaN','24.22.1-rc.1'])
   assert.throws(()=>assertNodeVersion(version),/24.22.1/);
 for(const version of ['24.22.1','24.22.2','24.23.0'])
   assert.doesNotThrow(()=>assertNodeVersion(version));
});

test('local Stripe settings reach only the backend and preserve the controlled return origin',()=>{
 const env=makeEnv({}, {STRIPE_TEST_SECRET_KEY:'sk_test_example',STRIPE_STUDIO_WEBHOOK_SECRET:'whsec_example',APP_ORIGIN:'https://wrong'},false);
 assert.equal(env.STRIPE_TEST_SECRET_KEY,'sk_test_example');assert.equal(env.STRIPE_STUDIO_WEBHOOK_SECRET,'whsec_example');
 assert.equal(env.APP_ORIGIN,'http://localhost:5173');
});

test('Vite prints the same origin the API accepts for sign-in',()=>{
 for(const email of [false,true]){
  const env=makeEnv({}, {BREVO_API_KEY:'local-test-key'},email),args=viteArgs(env);
  assert.deepEqual(args,['--host','localhost','--port','5173','--strictPort']);
  assert.equal(`http://${args[1]}:${args[3]}`,new URL(env.APP_ORIGIN).origin);
 }
});

test('ARBOR_DEV_DB gives a copy its own database project and port',()=>{
 assert.deepEqual(devDatabase(undefined,false),{project:'arbor-team-demo',port:'25434'});
 assert.deepEqual(devDatabase('',true),{project:'arbor-team-email',port:'25435'});
 const own=devDatabase('agent-1',false);
 assert.equal(own.project,'arbor-team-demo-agent-1');
 assert.ok(Number(own.port)>=26000 && Number(own.port)<27000);
 assert.deepEqual(devDatabase('agent-1',false),own);
 assert.notEqual(devDatabase('agent-1',true).project,own.project);
 const env=makeEnv({ARBOR_DEV_DB:'agent-1'},{},false);
 assert.equal(env.PGPORT,own.port);assert.equal(env.DEV_DB_PROJECT,own.project);
 for(const bad of ['Agent','a b','../x','-x','a'.repeat(32)]) assert.throws(()=>devDatabase(bad,false),/ARBOR_DEV_DB/);
});
