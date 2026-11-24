// Runs the project's checks locally the way GitHub CI does, with one command and a short summary.
// Each step's full output goes to .local/verify/<step>.log; only failures are printed.
//
//   npm run verify              everything CI runs for the app (needs Docker for the test database)
//   npm run verify -- --quick   no Docker: builds, type checks, unit tests, deploy-script tests
//   npm run verify -- --full    also reader gateway tests, the Docker image and the AWS template
//   npm run test:db             start the disposable test database and print its settings
//   npm run test:db -- stop     remove it
import { spawn, spawnSync } from 'node:child_process';
import { createWriteStream, existsSync, mkdirSync, readFileSync, readdirSync } from 'node:fs';
import { setTimeout as delay } from 'node:timers/promises';
import { fileURLToPath, pathToFileURL } from 'node:url';
import path from 'node:path';
import { assertNodeVersion, dependencyState } from './dev.mjs';

const root = fileURLToPath(new URL('../', import.meta.url));
const logs = path.join(root, '.local', 'verify');
const postgresImage = 'postgres:16.14-bookworm@sha256:64154d0babcb1741988719e703419af0382b19953706149f9872fbd0f438efa8';
export const testDb = { container: 'arbor-verify-db', port: Number(process.env.ARBOR_TEST_DB_PORT || 25436) };

/** Settings the integration tests read. Trust auth on loopback only; the data lives in memory. */
export function testDbEnv(port = testDb.port) {
  return { PGHOST: '127.0.0.1', PGPORT: String(port), PGUSER: 'postgres', PGDATABASE: 'postgres' };
}

/**
 * Checks never inherit database, email, payment or signing settings from the caller's shell, so
 * they cannot reach a real database or send real mail. This mirrors the clean CI runner.
 */
export function cleanEnv(parent) {
  const env = { ...parent };
  for (const key of Object.keys(env))
    if (/^(PG|DATABASE_URL$|EMAIL_|BREVO_|SENDGRID_|JWT_|STRIPE_|ACCESS_|NODE_ENV$)/i.test(key)) delete env[key];
  return env;
}

const npm = (...args) => {
  const cli = process.env.npm_execpath;
  return cli && existsSync(cli) ? [process.execPath, cli, ...args] : ['npm', ...args];
};

function docker(args, options = {}) {
  return spawnSync('docker', args, { encoding: 'utf8', ...options });
}

/** Start the disposable database, or reuse it if it is already running. Returns true if started. */
export async function startTestDb() {
  if (docker(['info', '--format', '{{.ServerVersion}}']).status !== 0)
    throw new Error('Docker is not running. Start Docker, or use npm run verify -- --quick.');
  const state = docker(['inspect', '-f', '{{.State.Running}}', testDb.container]).stdout?.trim();
  if (state === 'true') return false;
  if (state === 'false') docker(['rm', '-f', testDb.container]);
  const run = docker(['run', '-d', '--rm', '--name', testDb.container, '-e', 'POSTGRES_HOST_AUTH_METHOD=trust',
    '-p', `127.0.0.1:${testDb.port}:5432`, '--tmpfs', '/var/lib/postgresql/data', postgresImage]);
  if (run.status !== 0)
    throw new Error(`Could not start the test database on port ${testDb.port}: ${run.stderr.trim()}\n` +
      'If the port is taken, set ARBOR_TEST_DB_PORT to a free port.');
  // The image's first-run setup server listens on a socket only; TCP answers once it is really up.
  for (let i = 0; i < 60; i++) {
    if (docker(['exec', testDb.container, 'pg_isready', '-q', '-h', '127.0.0.1', '-U', 'postgres']).status === 0) return true;
    await delay(1000);
  }
  throw new Error(`The test database did not become ready. See: docker logs ${testDb.container}`);
}

export function stopTestDb() {
  docker(['rm', '-f', testDb.container]);
}

/** Run one step quietly; on failure print the end of its log. */
async function step(name, slug, argv, options = {}) {
  const log = path.join(logs, `${slug}.log`);
  const started = Date.now();
  process.stdout.write(`  ${name} ... `);
  const out = createWriteStream(log);
  const code = await new Promise((resolve) => {
    const child = spawn(argv[0], argv.slice(1), { cwd: root, env: options.env ?? cleanEnv(process.env), stdio: ['ignore', 'pipe', 'pipe'] });
    child.stdout.pipe(out, { end: false });
    child.stderr.pipe(out, { end: false });
    child.once('error', (error) => { out.write(`\n${error.message}\n`); resolve(127); });
    child.once('close', resolve);
  });
  await new Promise((resolve) => out.end(resolve));
  const seconds = Math.round((Date.now() - started) / 1000);
  const ok = code === 0;
  console.log(`${ok ? 'ok' : 'FAILED'} (${seconds}s)`);
  if (!ok) {
    const tail = readFileSync(log, 'utf8').trimEnd().split('\n').slice(-40).join('\n');
    console.log(`\n----- last lines of ${path.relative(root, log)} -----\n${tail}\n-----\n`);
  }
  return { name, ok, log: path.relative(root, log), seconds };
}

function skipped(name, reason) {
  console.log(`  ${name} ... skipped (${reason})`);
  return { name, ok: true, skipped: reason };
}

const onPath = (command) => spawnSync(command, ['--version'], { stdio: 'ignore' }).status === 0;

async function verify(mode) {
  assertNodeVersion();
  mkdirSync(logs, { recursive: true });
  const results = [];
  const run = async (...args) => { const result = await step(...args); results.push(result); return result.ok; };
  console.log(`ARBOR checks (${mode}). Full output: .local/verify/\n`);

  console.log('Dependencies');
  for (const dir of ['backend', 'frontend']) {
    const deps = dependencyState(dir);
    if (deps.current) results.push(skipped(`${dir} packages`, 'already installed'));
    else if (await run(`${dir} packages (npm ci)`, `install-${dir}`, npm('ci', '--prefix', dir))) deps.save();
    else return finish(results);
  }

  console.log('\nApp');
  await run('Backend: build, type check, unit tests', 'backend', npm('run', 'check', '--prefix', 'backend'));
  await run('Frontend: type-cache guard', 'frontend-type-cache', ['python3', 'deploy/test_frontend_type_cache.py']);
  await run('Frontend: unit tests and build', 'frontend', npm('run', 'check', '--prefix', 'frontend'));
  await run('Local launcher tests', 'launcher', npm('run', 'test:dev'));

  console.log('\nDeployment scripts');
  const deployTests = readdirSync(path.join(root, 'deploy')).filter((f) => /^test_.*\.py$/.test(f) && f !== 'test_frontend_type_cache.py').sort();
  for (const file of deployTests)
    await run(file, file.replace(/\.py$/, ''), ['python3', `deploy/${file}`]);
  await run('rles-edge.test.mjs', 'rles-edge', [process.execPath, '--test', 'deploy/rles-edge.test.mjs']);
  await run('AWS setup tool (npm run aws)', 'aws-tool', [process.execPath, '--test', 'deploy/aws/arbor-aws.test.mjs']);
  await run('Shell syntax', 'shell-syntax', ['bash', '-c', 'bash -n deploy/deploy-arbor.sh && bash -n deploy/aws/host/arbor && bash -n scripts/package-source.sh']);

  if (mode !== 'quick') {
    console.log('\nDatabase tests (disposable PostgreSQL in Docker)');
    let started = false;
    try {
      started = await startTestDb();
      const env = { ...cleanEnv(process.env), ...testDbEnv() };
      await run('Backend integration tests', 'backend-integration', npm('run', 'test:integration', '--prefix', 'backend'), { env });
      await run('Frontend integration tests', 'frontend-integration', npm('run', 'test:integration', '--prefix', 'frontend'), { env });
      await run('Reader load smoke test', 'load-smoke', npm('run', 'test:load', '--prefix', 'backend', '--', '--profile', 'smoke', '--output', '../.local/verify/load-smoke.json'), { env });
    } catch (error) {
      console.log(`FAILED\n  ${error.message}`);
      results.push({ name: 'Test database', ok: false });
    } finally {
      if (started) stopTestDb();
    }
  }

  if (mode === 'full') {
    console.log('\nFull');
    const venv = path.join(root, '.local', 'reader-venv');
    const python = path.join(venv, process.platform === 'win32' ? 'Scripts/python.exe' : 'bin/python');
    await run('Reader gateway tests', 'reader', ['bash', '-c',
      `{ [ -x "${python}" ] || python3 -m venv "${venv}"; } && "${python}" -m pip install -q -r deploy/reader/setup-requirements.txt && "${python}" -m unittest discover -s deploy/reader -v`]);
    if (await run('Docker image build', 'docker-build', ['docker', 'build', '-t', 'arbor-jwt-ci-app', '.'])) {
      // container-auth.mjs restarts this exact Compose project, as in CI.
      const compose = ['docker', 'compose', '-p', 'arbor-jwt-ci', '-f', 'compose.mvc.yml'];
      if (await run('Demo container start', 'container-start', [...compose, 'up', '-d', '--no-build', '--wait']))
        await run('Sign-in survives container restart', 'container-auth', [process.execPath, 'backend/test/container-auth.mjs']);
      await step('Demo container cleanup', 'container-cleanup', [...compose, 'down', '--volumes']);
    }
    const shellcheck = onPath('shellcheck') ? ['shellcheck'] : onPath('uvx') ? ['uvx', '--from', 'shellcheck-py==0.10.0.1', 'shellcheck'] : null;
    results.push(shellcheck
      ? await step('AWS server tool (shellcheck)', 'aws-shellcheck', [...shellcheck, 'deploy/aws/host/arbor'])
      : skipped('AWS server tool (shellcheck)', 'install shellcheck or uv'));
    const lint = onPath('cfn-lint') ? ['cfn-lint'] : onPath('uvx') ? ['uvx', 'cfn-lint==1.38.0'] : null;
    results.push(lint
      ? await step('AWS templates (cfn-lint)', 'aws-cfn-lint', [...lint, 'deploy/aws/arbor.yaml', 'deploy/aws/agent-access.yaml'])
      : skipped('AWS template (cfn-lint)', 'install cfn-lint or uv'));
  }
  return finish(results);
}

function finish(results) {
  const failed = results.filter((r) => !r.ok);
  console.log(failed.length
    ? `\n${failed.length} check(s) FAILED:\n${failed.map((r) => `  - ${r.name}${r.log ? `  (${r.log})` : ''}`).join('\n')}`
    : `\nAll ${results.length} checks passed.`);
  return failed.length ? 1 : 0;
}

async function testDbCommand(action) {
  if (action === 'stop') { stopTestDb(); console.log(`Removed ${testDb.container}.`); return 0; }
  if (action && action !== 'start') throw new Error('Usage: npm run test:db [-- start|stop]');
  await startTestDb();
  const env = testDbEnv();
  console.log(`Test database ${testDb.container} is running on 127.0.0.1 only, with no password (data is in memory and disappears on stop).`);
  console.log('Run one integration test with these settings, for example:\n');
  console.log(`  cd backend && ${Object.entries(env).map(([k, v]) => `${k}=${v}`).join(' ')} \\\n    npx tsx --test test/integration/primary.test.ts\n`);
  console.log('Stop it with: npm run test:db -- stop');
  return 0;
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  const args = process.argv.slice(2);
  const main = args[0] === 'db'
    ? testDbCommand(args[1])
    : (async () => {
      const flags = new Set(args);
      for (const flag of flags) if (!['--quick', '--full'].includes(flag)) throw new Error(`Unknown option ${flag}. Use --quick or --full.`);
      if (flags.size > 1) throw new Error('Use --quick or --full, not both.');
      return verify(flags.has('--quick') ? 'quick' : flags.has('--full') ? 'full' : 'standard');
    })();
  main.then((code) => { process.exitCode = code; }, (error) => { console.error(`verify: ${error.message}`); process.exitCode = 1; });
}
