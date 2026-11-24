import { spawn } from 'node:child_process';
import { existsSync, readFileSync, mkdirSync, writeFileSync, rmSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { createServer } from 'node:net';
import { parseEnv } from 'node:util';
import { fileURLToPath, pathToFileURL } from 'node:url';
import path from 'node:path';

const root = fileURLToPath(new URL('../', import.meta.url));
/** The running launcher's process ID, so `npm run dev:stop` can stop it from another terminal. */
export const pidFile = path.join(root, '.local', 'dev.pid');
const stripeNames = ['STRIPE_TEST_SECRET_KEY', 'STRIPE_STUDIO_WEBHOOK_SECRET'];
const emailNames = ['EMAIL_PROVIDER','BREVO_API_KEY','SENDGRID_API_KEY','EMAIL_FROM','EMAIL_REPLY_TO','EMAIL_FROM_NAME','EMAIL_POSTAL_ADDRESS','EMAIL_WORKER_INTERVAL_MS'];
/**
 * Build an isolated demo/email environment instead of inheriting database or signing credentials
 * from another deployment.
 */
export function makeEnv(parent, local, email) {
  const own = devDatabase(parent.ARBOR_DEV_DB, email);
  const env = { ...parent };
  for (const key of Object.keys(env)) {
    if (/^(PG|DATABASE_URL$|EMAIL_|BREVO_|SENDGRID_|JWT_)/i.test(key)) delete env[key];
  }
  for (const key of stripeNames) if (local[key] !== undefined) env[key] = local[key];
  if (email) for (const key of emailNames) if (local[key] !== undefined) env[key] = local[key];
  const keyName = env.EMAIL_PROVIDER?.trim().toLowerCase() === 'sendgrid' ? 'SENDGRID_API_KEY' : 'BREVO_API_KEY';
  if (email && !env[keyName]?.trim()) throw new Error(`Add ${keyName} to the root .env.local before running npm run dev:email.`);
  Object.assign(env, {
    NODE_ENV:'development', HOST:'127.0.0.1', PORT:'8080', APP_ORIGIN:'http://localhost:5173',
    ENABLE_DEMO_LOGIN: String(!email), EMAIL_ENABLED: String(email),
    PGHOST:'127.0.0.1', PGPORT:own.port, PGUSER:'arbor_mvc',
    PGDATABASE:email ? 'arbor_email_mvc_dev' : 'arbor_mvc_dev',
    JWT_DEV_KEY_FILE:path.join(root,'.local',email ? 'email-jwt.key' : 'demo-jwt.key'),
  });
  env.DEV_DB_NAME=env.PGDATABASE; env.DEV_DB_PORT=env.PGPORT; env.DEV_DB_PROJECT=own.project;
  return env;
}
/**
 * Every copy of the project on a computer shares one sample database by default. ARBOR_DEV_DB=<name>
 * gives a copy (for example an agent's worktree) its own database, Compose project and port, so a
 * branch's new migrations never reach the database other copies use.
 */
export function devDatabase(name, email) {
  const project = email ? 'arbor-team-email' : 'arbor-team-demo';
  if (!name) return { project, port: email ? '25435' : '25434' };
  if (!/^[a-z0-9][a-z0-9-]{0,30}$/.test(name))
    throw new Error('ARBOR_DEV_DB may use lowercase letters, digits and dashes (up to 31 characters).');
  const offset = createHash('sha256').update(`${project}-${name}`).digest().readUInt16BE(0) % 1000;
  return { project: `${project}-${name}`, port: String(26000 + offset) };
}
/** Strip server-only secrets from the environment inherited by Vite and dependency installation. */
export function frontendEnv(parent) {
  const env={...parent};
  for(const key of Object.keys(env)) if(/^(PG|DATABASE_URL$|EMAIL_|BREVO_|SENDGRID_|JWT_|STRIPE_)/i.test(key)) delete env[key];
  env.NODE_ENV='development'; return env;
}
/**
 * Vite listens on APP_ORIGIN's own host name, so the address it prints is the origin the API accepts
 * for sign-in (a 127.0.0.1 page is a different origin from localhost).
 */
export function viteArgs(env) {
  const origin=new URL(env.APP_ORIGIN);
  return ['--host',origin.hostname,'--port',origin.port,'--strictPort'];
}
/** Fail before launching either service when a required loopback port is already occupied. */
export async function assertFree(port) {
  await new Promise((resolve,reject) => {
    const server=createServer();
    server.once('error',()=>reject(new Error(`Port ${port} is already in use. Stop the old local process before starting this launcher.`)));
    server.listen(port,'127.0.0.1',()=>server.close(resolve));
  });
}
export function assertNodeVersion(version = process.versions.node) {
  const parts = /^(\d+)\.(\d+)\.(\d+)$/.exec(version);
  const [major, minor, patch] = parts ? parts.slice(1).map(Number) : [];
  if (major !== 24 || minor < 22 || (minor === 22 && patch < 1))
    throw new Error('Install Node 24.22.1 or newer in the 24 LTS line (use nvm install && nvm use).');
}
/**
 * Fingerprint a package's lockfile and the Node version, so `npm ci` reruns only when either
 * changes. The launcher and `npm run verify` share the stamp in .local/.
 */
export function dependencyState(dir) {
  const hash=createHash('sha256').update(readFileSync(path.join(root,dir,'package-lock.json'))).update(process.versions.node).digest('hex');
  const stamp=path.join(root,'.local',`${dir}-dependencies`);
  const current=existsSync(path.join(root,dir,'node_modules')) && existsSync(stamp) && readFileSync(stamp,'utf8')===hash;
  return { current, save:()=>{ mkdirSync(path.dirname(stamp),{recursive:true}); writeFileSync(stamp,hash); } };
}
/**
 * Prepare dependencies and the isolated database, then supervise API/Vite together so one failed
 * child shuts down the other.
 */
async function main() {
  const args=process.argv.slice(2);
  if(args.some(a=>a!=='--email')) throw new Error('Usage: npm run dev OR npm run dev:email');
  assertNodeVersion();
  const email=args.includes('--email');
  const file=path.join(root,'.env.local');
  const local=existsSync(file) ? parseEnv(readFileSync(file,'utf8')) : {};
  const env=makeEnv(process.env,local,email);
  const clean=frontendEnv(process.env);
  const npmCli=process.env.npm_execpath;
  if(!npmCli || !existsSync(npmCli)) throw new Error('Start with npm run dev or npm run dev:email from the repository root.');
  const children=new Set(); let stopping=false;
  function child(command,args,options={}) {
    const p=spawn(command,args,{cwd:root,env:clean,stdio:'inherit',...options});
    children.add(p); p.once('exit',()=>children.delete(p)); return p;
  }
  function run(command,args,options) {
    return new Promise((resolve,reject)=>{
      const p=child(command,args,options);
      p.once('error',()=>reject(new Error(`Could not start ${path.basename(command)}. Check that it is installed and on PATH.`)));
      p.once('exit',code=>code===0 ? resolve() : reject(new Error(`${path.basename(command)} exited with code ${code}. See the error above.`)));
    });
  }
  function stop(code=0) {
    if(stopping)return; stopping=true;
    for(const p of children) {
      if(process.platform==='win32') spawn('taskkill',['/pid',String(p.pid),'/T','/F'],{stdio:'ignore'});
      else {try {process.kill(-p.pid,'SIGTERM');} catch {p.kill('SIGTERM');}}
    }
    process.exitCode=code;
    setTimeout(()=>process.exit(code),2500).unref();
  }
  process.once('SIGINT',()=>stop()); process.once('SIGTERM',()=>stop());
  try {
    await assertFree(8080); await assertFree(5173);
    mkdirSync(path.dirname(pidFile),{recursive:true}); writeFileSync(pidFile,String(process.pid));
    process.once('exit',()=>{ try { if(readFileSync(pidFile,'utf8')===String(process.pid)) rmSync(pidFile); } catch {} });
    await run('docker',['info','--format','{{.ServerVersion}}']);
    mkdirSync(path.join(root,'.local'),{recursive:true});
    for(const dir of ['backend','frontend']) {
      const deps=dependencyState(dir);
      if(!deps.current) { await run(process.execPath,[npmCli,'ci','--prefix',dir]); deps.save(); }
    }
    await run('docker',['compose','-p',env.DEV_DB_PROJECT,'-f','compose.dev.yml','up','-d','--wait','db'],{env:{...clean,DEV_DB_NAME:env.DEV_DB_NAME,DEV_DB_PORT:env.DEV_DB_PORT}});
    await run(process.execPath,[npmCli,'run','setup:demo','--prefix','backend'],{env});
    console.log(`\nMode: ${email?'REAL EMAIL — demo buttons off':'DEMO — real emails OFF; use Member/Admin demo'}`);
    console.log(`Local database: ${env.PGDATABASE} at 127.0.0.1:${env.PGPORT} (Docker project ${env.DEV_DB_PROJECT})`);
    console.log('API: http://localhost:8080 | Frontend: http://localhost:5173');
    console.log('Ctrl+C stops the API and Vite. Database and saved data remain.');
    const launch=(args,options)=>{
      const p=child(process.execPath,args,{detached:process.platform!=='win32',...options});
      p.once('error',()=>stop(1)); p.once('exit',code=>{if(!stopping){console.error('A development process stopped; shutting down the other process.');stop(code || 1);}});
    };
    launch([path.join(root,'backend/node_modules/tsx/dist/cli.mjs'),'watch','src/server.ts'],{cwd:path.join(root,'backend'),env});
    launch([path.join(root,'frontend/node_modules/vite/bin/vite.js'),...viteArgs(env)],{cwd:path.join(root,'frontend'),env:clean});
  } catch(error) { stop(1); throw error; }
}
if(process.argv[1] && import.meta.url===pathToFileURL(path.resolve(process.argv[1])).href) {
  main().catch(error=>{console.error(`Setup stopped: ${error.message}`);process.exitCode=1;});
}
