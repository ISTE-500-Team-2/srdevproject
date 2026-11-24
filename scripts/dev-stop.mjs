// Stops a launcher started with `npm run dev` (or dev:email) in another terminal or in the
// background. The launcher records its process ID in .local/dev.pid and shuts down the API and
// Vite when it receives SIGTERM. The local database keeps running and keeps its data.
//
// `npm run dev:stop -- --remove-db` also deletes this copy's own database, and only when
// ARBOR_DEV_DB names one; the shared default database is never removed here.
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync, rmSync } from 'node:fs';
import { setTimeout as delay } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { pidFile, devDatabase } from './dev.mjs';

const fail = (message) => { console.error(message); process.exit(1); };
const args = process.argv.slice(2);
if (args.some((a) => a !== '--remove-db')) fail('Usage: npm run dev:stop [-- --remove-db]');
const removeDb = args.includes('--remove-db');
if (removeDb && !process.env.ARBOR_DEV_DB)
  fail('--remove-db only removes a database named with ARBOR_DEV_DB. The shared sample database is kept.');

const alive = (pid) => { try { process.kill(pid, 0); return true; } catch (error) { return error.code === 'EPERM'; } };

const pid = existsSync(pidFile) ? Number(readFileSync(pidFile, 'utf8')) : NaN;
if (!Number.isInteger(pid) || pid <= 0 || !alive(pid)) {
  rmSync(pidFile, { force: true });
  console.log('The development site is not running.');
} else {
  if (process.platform === 'win32') spawnSync('taskkill', ['/pid', String(pid), '/T', '/F'], { stdio: 'ignore' });
  else process.kill(pid, 'SIGTERM');
  for (let i = 0; i < 30 && alive(pid); i++) await delay(500);
  if (alive(pid)) {
    console.error(`The launcher (process ${pid}) did not stop. Stop it with: kill -9 ${pid}`);
    process.exitCode = 1;
  } else console.log(removeDb ? 'Stopped the development site.' : 'Stopped the development site. The local database and its data are kept.');
}

if (removeDb && !process.exitCode) {
  const root = fileURLToPath(new URL('../', import.meta.url));
  for (const email of [false, true]) {
    const own = devDatabase(process.env.ARBOR_DEV_DB, email);
    // compose.dev.yml requires these to be set; their values don't matter for removal.
    const down = spawnSync('docker', ['compose', '-p', own.project, '-f', 'compose.dev.yml', 'down', '--volumes'],
      { cwd: root, env: { ...process.env, DEV_DB_NAME: 'removing', DEV_DB_PORT: own.port }, stdio: 'ignore' });
    if (down.status !== 0) { console.error(`Could not remove ${own.project}. Is Docker running?`); process.exitCode = 1; }
  }
  if (!process.exitCode) console.log(`Removed this copy's database (ARBOR_DEV_DB=${process.env.ARBOR_DEV_DB}).`);
}
