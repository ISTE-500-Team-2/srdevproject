// Stops a launcher started with `npm run dev` (or dev:email) in another terminal or in the
// background. The launcher records its process ID in .local/dev.pid and shuts down the API and
// Vite when it receives SIGTERM. The local database keeps running and keeps its data.
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync, rmSync } from 'node:fs';
import { setTimeout as delay } from 'node:timers/promises';
import { pidFile } from './dev.mjs';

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
  } else console.log('Stopped the development site. The local database and its data are kept.');
}
