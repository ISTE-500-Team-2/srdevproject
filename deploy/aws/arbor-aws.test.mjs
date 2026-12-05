// Tests npm run aws against a stand-in AWS CLI (test/fake-aws.mjs). They check the order of
// operations, what is safe to rerun, where it stops for a person, and that secrets never show.
// They don't prove the real AWS APIs behave the same; that needs one run in a real account.
import { test, before, after } from 'node:test';
import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { chmodSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { crc32, deflateRawSync } from 'node:zlib';
import { fileURLToPath } from 'node:url';
import { packageTag, readZipEntry, validateSettings, defaultSettings, checkGatewayList, checkSendGridKey } from './arbor-aws.mjs';
import { generateKeyPairSync } from 'node:crypto';

const here = path.dirname(fileURLToPath(import.meta.url));
const tool = path.join(here, 'arbor-aws.mjs');
const fake = path.join(here, 'test', 'fake-aws.mjs');
let dir, server, healthBase;

/** A zip with the given entries, stored or deflated, the way git archive lays them out. */
function zip(entries) {
  const locals = [], centrals = [];
  let offset = 0;
  for (const { name, text, deflate } of entries) {
    const data = Buffer.from(text), body = deflate ? deflateRawSync(data) : data, n = Buffer.from(name);
    const local = Buffer.alloc(30); local.writeUInt32LE(0x04034b50, 0); local.writeUInt16LE(20, 4); local.writeUInt16LE(deflate ? 8 : 0, 8);
    local.writeUInt32LE(crc32(data), 14); local.writeUInt32LE(body.length, 18); local.writeUInt32LE(data.length, 22); local.writeUInt16LE(n.length, 26);
    const central = Buffer.alloc(46); central.writeUInt32LE(0x02014b50, 0); central.writeUInt16LE(20, 6); central.writeUInt16LE(deflate ? 8 : 0, 10);
    central.writeUInt32LE(crc32(data), 16); central.writeUInt32LE(body.length, 20); central.writeUInt32LE(data.length, 24); central.writeUInt16LE(n.length, 28); central.writeUInt32LE(offset, 42);
    locals.push(local, n, body); centrals.push(central, n);
    offset += 30 + n.length + body.length;
  }
  const cd = Buffer.concat(centrals), end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0); end.writeUInt16LE(entries.length, 8); end.writeUInt16LE(entries.length, 10); end.writeUInt32LE(cd.length, 12); end.writeUInt32LE(offset, 16);
  return Buffer.concat([...locals, cd, end]);
}
const template = readFileSync(path.join(here, 'arbor.yaml'), 'utf8');
function sourcePackage(name, commit, { withTemplate = true } = {}) {
  const file = path.join(dir, name);
  writeFileSync(file, zip([
    { name: 'arbor/README.md', text: 'x'.repeat(500), deflate: true },
    ...(withTemplate ? [{ name: 'arbor/deploy/aws/arbor.yaml', text: `${template}# template from ${commit.slice(0, 8)}`, deflate: true }] : []),
    { name: 'arbor/VERSION.txt', text: `ARBOR source package\nVersion label: handoff-01\nCommit: ${commit}\nCommit date: 2026-11-24\n`, deflate: true },
  ]));
  return file;
}

function freshAccount(extra = {}) {
  const old = new Date(Date.now() - 3600000).toISOString();
  writeFileSync(path.join(dir, 'state.json'), JSON.stringify({ calls: [], events: [], objects: {}, images: [], stack: null,
    secrets: { 'arn:secret:arbor/integrations': { value: '{"SENDGRID_API_KEY":"","STRIPE_TEST_SECRET_KEY":"sk_test_keepme","STRIPE_STUDIO_WEBHOOK_SECRET":"whsec_keepme"}', created: old, changed: old },
      'arn:secret:arbor/access-card-hash-key': { value: 'generated'.repeat(8), created: old, changed: old } }, ...extra }));
}
const state = () => JSON.parse(readFileSync(path.join(dir, 'state.json'), 'utf8'));
const patch = (change) => writeFileSync(path.join(dir, 'state.json'), JSON.stringify({ ...state(), ...change }));
function writeSettings(parameters = {}) {
  writeFileSync(path.join(dir, 'settings.json'), JSON.stringify({ ...defaultSettings, parameters: { ...defaultSettings.parameters, StudioContactEmail: 'owner@studio.example', ...parameters } }));
}
function run(args, input, cwd, extraEnv = {}, script = tool, copyTo) {
  if (copyTo) writeFileSync(path.join(copyTo, 'arbor-aws.mjs'), readFileSync(tool));
  return new Promise((resolve) => {
    const child = execFile(process.execPath, [script, ...args], { cwd,
      env: { ...process.env, AWS_REGION: '', AWS_DEFAULT_REGION: '', ARBOR_AWS_CLI: fake, FAKE_AWS_STATE: path.join(dir, 'state.json'), ARBOR_AWS_SETTINGS: path.join(dir, 'settings.json'), ARBOR_AWS_POLL_MS: '1', ARBOR_AWS_HEALTH_BASE: healthBase, ...extraEnv },
    }, (error, stdout, stderr) => resolve({ code: error ? error.code : 0, out: stdout + stderr }));
    child.stdin.end(input ?? '');
  });
}

before(async () => {
  dir = mkdtempSync(path.join(tmpdir(), 'arbor-aws-test-'));
  chmodSync(fake, 0o755);
  server = createServer((req, res) => { res.writeHead(req.url === '/api/health' ? 200 : 404); res.end('{"data":{"status":"ok"}}'); });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  healthBase = `http://127.0.0.1:${server.address().port}`;
});
after(() => { server.close(); rmSync(dir, { recursive: true, force: true }); });

test('reads the release tag from a package, deflated or stored, the way the build does', () => {
  assert.equal(packageTag(sourcePackage('a.zip', 'ddd01988aaaabbbbcccc')), 'handoff-01-ddd01988');
  const stored = path.join(dir, 'stored.zip');
  writeFileSync(stored, zip([{ name: 'x/VERSION.txt', text: 'Version label: rc2\nCommit: 0123456789abcdef\n' }]));
  assert.equal(packageTag(stored), 'rc2-01234567');
  assert.throws(() => packageTag(path.join(dir, 'missing.zip')), /No source package/);
  const github = path.join(dir, 'github.zip');
  writeFileSync(github, zip([{ name: 'x/README.md', text: 'hi' }]));
  assert.throws(() => packageTag(github), /no VERSION.txt/);
  assert.equal(readZipEntry(github, 'VERSION.txt'), null);
});

test('settings are checked before anything touches AWS', () => {
  assert.deepEqual(validateSettings(defaultSettings), []);
  const bad = validateSettings({ stack: 'Arbor', region: 'virginia', parameters: { ImageTag: 'x', DatabaseSetup: 'restore', EmailEnabled: 'yes', DeletionProtection: true } });
  assert.ok(validateSettings({ ...defaultSettings, cloudFormationRoleArn: 'arn:aws:iam::123456789012:role/x' }).some((p) => p.includes('go together')),
    'the agent role without the role boundary would fail inside AWS; catch it first');
  for (const text of ['stack:', 'region:', 'parameters.ImageTag', 'RestoreDumpKey', 'EmailEnabled', 'DeletionProtection: must be a string'])
    assert.ok(bad.some((p) => p.includes(text)), `expected a problem about ${text}: ${bad.join(' | ')}`);
});

test('first deploy builds everything in order, and rerunning it changes nothing', async () => {
  freshAccount(); writeSettings();
  const pkg = sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc');
  const first = await run(['deploy', pkg]);
  assert.equal(first.code, 0, first.out);
  const s = state();
  assert.equal(s.stack.status, 'UPDATE_COMPLETE');
  assert.equal(s.stack.params.ImageTag, 'handoff-01-ddd01988');
  assert.equal(s.stack.params.StudioContactEmail, 'owner@studio.example');
  assert.equal(s.stack.params.CloudFrontPrefixList, 'pl-0123abcd', 'the load balancer must let CloudFront in');
  const order = ['cloudformation create-stack', 's3 cp', 'codebuild start-build', 'cloudformation update-stack'].map((c) => s.calls.indexOf(c));
  assert.deepEqual([...order].sort((a, b) => a - b), order, s.calls.join('\n'));
  assert.ok(!s.calls.some((c) => c.startsWith('ssm send-command')), 'a first deploy has no running server to migrate');
  assert.match(first.out, /is live at https:\/\/d1\.cloudfront\.net/);
  assert.equal(s.lastTemplate, '# template from ddd01988', 'the stack template comes from the package being deployed');
  assert.equal(s.lastRoleArn, null);
  assert.match(first.out, /promote-owner/);

  patch({ calls: [] });
  const again = await run(['deploy'], '', dir);
  assert.match(again.out, /Using the source package .*arbor-source-handoff-01-ddd01988\.zip/, 'deploy finds the package next to it');
  assert.equal(again.code, 0, again.out);
  assert.match(again.out, /already built/);
  assert.match(again.out, /Already up to date/);
  assert.ok(!state().calls.includes('codebuild start-build'));
  assert.ok(!state().calls.includes('cloudformation create-stack'));
});

test('a release with database changes snapshots and migrates before rolling out', async () => {
  patch({ calls: [], pendingMigrations: true });
  const next = sourcePackage('next.zip', 'eee02000aaaabbbbcccc');
  const r = await run(['deploy', next]);
  assert.equal(r.code, 0, r.out);
  const calls = state().calls;
  const check = calls.indexOf('ssm send-command arbor \'check-migrations\' \'handoff-01-eee02000\'');
  const migrate = calls.indexOf('ssm send-command arbor \'migrate\' \'handoff-01-eee02000\'');
  assert.ok(check >= 0 && migrate > check && calls.lastIndexOf('cloudformation update-stack') > migrate, `${calls.join('\n')}\n${r.out}`);
  assert.equal(state().stack.params.ImageTag, 'handoff-01-eee02000');
  assert.match(r.out, /Snapshot/);
});

test('a failed rollout reports CloudFormation\'s reason and exits 1', async () => {
  patch({ calls: [], failNextUpdate: true });
  writeSettings({ AlertEmail: 'alerts@studio.example' });
  const r = await run(['deploy', path.join(dir, 'next.zip')]);
  assert.equal(r.code, 1, r.out);
  assert.match(r.out, /FAILURE signal/);
  assert.match(r.out, /UPDATE_ROLLBACK_COMPLETE/);
});

test('rollback goes to the previous release, or one that was built here', async () => {
  patch({ calls: [] });
  const previous = await run(['rollback']);
  assert.equal(previous.code, 0, previous.out);
  assert.match(previous.out, /from handoff-01-eee02000 to the release before it, handoff-01-ddd01988/);
  assert.equal(state().stack.params.ImageTag, 'handoff-01-ddd01988');
  assert.equal((await run(['rollback'])).code, 1, 'nothing older than the first release');
  assert.equal((await run(['rollback', 'handoff-01-nope'])).code, 1);
  const r = await run(['rollback', 'handoff-01-ddd01988']);
  assert.equal(r.code, 0, r.out);
  assert.equal(state().lastTemplate, 'previous', 'a rollback keeps the deployed template; the working folder may be newer');
  assert.equal(state().stack.params.ImageTag, 'handoff-01-ddd01988');
  assert.equal(state().stack.params.AlertEmail, '', 'rollback leaves the other parameters as they were');
});

test('moving the RIT records stops for the dump, then for the card key, and never deletes', async () => {
  freshAccount(); writeSettings({ DatabaseSetup: 'restore', RestoreDumpKey: 'transfer/arbor-to-aws.dump' });
  const pkg = path.join(dir, 'arbor-source-handoff-01-ddd01988.zip');
  const noDump = await run(['deploy', pkg]);
  assert.equal(noDump.code, 3, noDump.out);
  assert.match(noDump.out, /NEEDS A PERSON: .*dump/);
  assert.equal(state().stack.params.ImageTag, '', 'the servers are not started without the data');

  const dump = path.join(dir, 'arbor-to-aws.dump');
  writeFileSync(dump, 'PGDMP fake');
  assert.equal((await run(['upload-dump', dump])).code, 0);
  const noKey = await run(['deploy', pkg]);
  assert.equal(noKey.code, 3, noKey.out);
  assert.match(noKey.out, /card key/);

  // A line copied straight out of the RIT env file still saves just the key.
  const key = await run(['card-key'], `ACCESS_CARD_HASH_KEY='${'k'.repeat(64)}'\n`);
  assert.equal(key.code, 0, key.out);
  assert.ok(!key.out.includes('k'.repeat(64)));
  assert.equal(state().secrets['arn:secret:arbor/access-card-hash-key'].value, 'k'.repeat(64));
  const done = await run(['deploy', pkg]);
  assert.equal(done.code, 0, done.out);
  assert.equal(state().stack.params.DatabaseSetup, 'restore');
  assert.ok(!state().calls.some((c) => /delete/.test(c)));

  const replace = await run(['card-key'], 'z'.repeat(64));
  assert.equal(replace.code, 3, 'replacing the card key of a running site is a person\'s decision');
});

test('secrets go through a file, keep the other keys, are never printed, and restart the app', async () => {
  patch({ calls: [] });
  const value = 'SG.not-a-real-key-but-secret-1234567890';
  const r = await run(['secret', 'SENDGRID_API_KEY'], `${value}\n`);
  assert.equal(r.code, 0, r.out);
  assert.ok(!r.out.includes(value));
  const saved = JSON.parse(state().secrets['arn:secret:arbor/integrations'].value);
  assert.equal(saved.SENDGRID_API_KEY, value);
  assert.equal(saved.STRIPE_TEST_SECRET_KEY, 'sk_test_keepme');
  assert.ok(state().calls.includes('ssm send-command arbor \'restart\''));
  assert.equal((await run(['secret', 'DATABASE_PASSWORD'], 'x')).code, 1);
  const live = await run(['secret', 'STRIPE_TEST_SECRET_KEY'], 'sk_live_123');
  assert.equal(live.code, 1);
  assert.match(live.out, /live Stripe key/);
  // A value with a line break would split the server's one-value-per-line settings file.
  const broken = await run(['secret', 'BREVO_API_KEY'], 'xkeysib-part1\npart2\n');
  assert.equal(broken.code, 1);
  assert.match(broken.out, /one line/);
  const pem = generateKeyPairSync('ec', { namedCurve: 'prime256v1' }).publicKey;
  assert.equal((await run(['secret', 'SENDGRID_WEBHOOK_PUBLIC_KEY'], pem.export({ type: 'spki', format: 'pem' }))).code, 0);
  assert.equal(JSON.parse(state().secrets['arn:secret:arbor/integrations'].value).SENDGRID_WEBHOOK_PUBLIC_KEY,
    pem.export({ type: 'spki', format: 'der' }).toString('base64'));
});

test('email can only be turned on once a SendGrid key is saved', async () => {
  freshAccount(); writeSettings({ EmailEnabled: 'true', EmailProvider: 'sendgrid', EmailFrom: 'hello@studio.example', EmailReplyTo: 'desk@studio.example' });
  const r = await run(['deploy', path.join(dir, 'arbor-source-handoff-01-ddd01988.zip')]);
  assert.equal(r.code, 3, r.out);
  assert.match(r.out, /SendGrid/);

  freshAccount(); writeSettings({ EmailEnabled: 'true', EmailProvider: 'brevo', EmailFrom: 'hello@studio.example', EmailReplyTo: 'desk@studio.example' });
  const brevo = await run(['deploy', path.join(dir, 'arbor-source-handoff-01-ddd01988.zip')]);
  assert.equal(brevo.code, 3, brevo.out);
  assert.match(brevo.out, /no Brevo key is saved/);
  assert.match(brevo.out, /secret BREVO_API_KEY/);
  const secrets = state().secrets;
  secrets['arn:secret:arbor/integrations'].value = JSON.stringify({ BREVO_API_KEY: 'xkeysib-test' });
  patch({ secrets });
  const sent = await run(['deploy', path.join(dir, 'arbor-source-handoff-01-ddd01988.zip')]);
  assert.equal(sent.code, 0, sent.out);
  assert.equal(state().stack.params.EmailProvider, 'brevo');
  assert.match(sent.out, /BREVO_WEBHOOK_TOKEN/);
  assert.ok(validateSettings({ ...defaultSettings, parameters: { ...defaultSettings.parameters, EmailProvider: 'mailchimp' } }).some((p) => p.includes('EmailProvider')));
});

test('server commands are limited to the arbor tool and quote their arguments', async () => {
  freshAccount(); writeSettings();
  assert.equal((await run(['deploy', path.join(dir, 'arbor-source-handoff-01-ddd01988.zip')])).code, 0);
  patch({ calls: [] });
  for (const bad of [['psql'], ['promote-owner', "x'; rm -rf / #@a.b"], ['logs', '10; reboot']])
    assert.equal((await run(['server', ...bad])).code, 1, bad.join(' '));
  assert.ok(!state().calls.some((c) => c.startsWith('ssm send-command')));
  const ok = await run(['server', 'promote-owner', 'owner@studio.example']);
  assert.equal(ok.code, 0, ok.out);
  assert.ok(state().calls.includes("ssm send-command arbor 'promote-owner' 'owner@studio.example'"));
  assert.equal(state().lastDocument, 'arbor-ToolDocument-abc123', 'the limited agent access only allows the arbor tool document');

  patch({ oldStackWithoutToolDocument: true });
  assert.equal((await run(['server', 'status'])).code, 0);
  assert.equal(state().lastDocument, 'AWS-RunShellScript', 'a stack from before the tool document still works for an administrator');
});

test('a broken stack, a failed build and missing credentials say who has to act', async () => {
  patch({ stack: { ...state().stack, status: 'ROLLBACK_COMPLETE' } });
  const broken = await run(['deploy', path.join(dir, 'next.zip')]);
  assert.equal(broken.code, 3, broken.out);
  assert.match(broken.out, /deletes it/);

  freshAccount({ failBuild: true }); writeSettings();
  const failed = await run(['deploy', path.join(dir, 'next.zip')]);
  assert.equal(failed.code, 1, failed.out);
  assert.match(failed.out, /ERESOLVE/);

  freshAccount({ noCredentials: true });
  const signedOut = await run(['check']);
  assert.equal(signedOut.code, 3, signedOut.out);
  assert.match(signedOut.out, /credentials/);
});

test('a package from before AWS hosting is refused before anything changes', async () => {
  freshAccount(); writeSettings();
  const old = await run(['deploy', sourcePackage('old.zip', 'aaa00000aaaabbbbcccc', { withTemplate: false })]);
  assert.equal(old.code, 1, old.out);
  assert.match(old.out, /predates AWS hosting/);
  assert.deepEqual(state().calls.filter((c) => !c.startsWith('sts')), []);
});

test('with agent access, every stack change goes through the CloudFormation role', async () => {
  freshAccount();
  writeFileSync(path.join(dir, 'settings.json'), JSON.stringify({ ...defaultSettings, cloudFormationRoleArn: 'arn:aws:iam::123456789012:role/arbor-cfn',
    parameters: { ...defaultSettings.parameters, RolePermissionsBoundary: 'arn:aws:iam::123456789012:policy/arbor-role-boundary' } }));
  const r = await run(['deploy', path.join(dir, 'arbor-source-handoff-01-ddd01988.zip')]);
  assert.equal(r.code, 0, r.out);
  assert.equal(state().lastRoleArn, 'arn:aws:iam::123456789012:role/arbor-cfn');
  assert.equal(state().stack.params.RolePermissionsBoundary, 'arn:aws:iam::123456789012:policy/arbor-role-boundary');
});

test('settings: created once with the questions to answer, then validated', async () => {
  rmSync(path.join(dir, 'settings.json'), { force: true });
  const created = await run(['settings']);
  assert.equal(created.code, 0, created.out);
  assert.match(created.out, /StudioContactEmail/);
  assert.match(created.out, /EmailPostalAddress/);
  assert.match((await run(['settings'])).out, /look valid/);

  rmSync(path.dirname(path.join(dir, 'settings.json')) + '/settings.json');
  freshAccount({ agentAccess: { CloudFormationRoleArn: 'arn:aws:iam::123456789012:role/arbor-agent-access-CloudFormationRole-X', RoleBoundaryArn: 'arn:aws:iam::123456789012:policy/arbor-role-boundary' } });
  const filled = await run(['settings']);
  assert.match(filled.out, /filled in its role and boundary/);
  const saved = JSON.parse(readFileSync(path.join(dir, 'settings.json'), 'utf8'));
  assert.equal(saved.cloudFormationRoleArn, 'arn:aws:iam::123456789012:role/arbor-agent-access-CloudFormationRole-X');
  assert.equal(saved.parameters.RolePermissionsBoundary, 'arn:aws:iam::123456789012:policy/arbor-role-boundary');
  assert.deepEqual(validateSettings(saved), []);
});

test('settings: takes the region from the AWS profile and finds agent access there', async () => {
  rmSync(path.join(dir, 'settings.json'), { force: true });
  freshAccount({ profileRegion: 'us-east-2', agentAccessRegion: 'us-east-2',
    agentAccess: { CloudFormationRoleArn: 'arn:aws:iam::123456789012:role/arbor-agent-access-CloudFormationRole-X', RoleBoundaryArn: 'arn:aws:iam::123456789012:policy/arbor-role-boundary' } });
  const filled = await run(['settings']);
  assert.match(filled.out, /Region us-east-2 \(from your AWS profile\)/);
  assert.match(filled.out, /filled in its role and boundary/);
  const saved = JSON.parse(readFileSync(path.join(dir, 'settings.json'), 'utf8'));
  assert.equal(saved.region, 'us-east-2');
  assert.equal(saved.cloudFormationRoleArn, 'arn:aws:iam::123456789012:role/arbor-agent-access-CloudFormationRole-X');
});

test('an organization that blocks the region stops for a person with the fix', async () => {
  writeSettings();
  freshAccount({ deniedRegion: 'us-east-1' });
  const result = await run(['check']);
  assert.equal(result.code, 3, result.out);
  assert.match(result.out, /NEEDS A PERSON/);
  assert.match(result.out, /organization blocks it there/);
  assert.match(result.out, /set "region" in \.local\/aws\/settings\.json/);
});

test('arbor-agent without the agent-access role is stopped before it touches the stack', async () => {
  writeSettings();
  freshAccount({ signedInAs: 'arbor-agent' });
  const result = await run(['deploy', sourcePackage('arbor-source-handoff-01-aaaaaaaa.zip', 'a'.repeat(40))]);
  assert.equal(result.code, 1, result.out);
  assert.match(result.out, /"cloudFormationRoleArn" is empty/);
  assert.ok(!state().calls.some((c) => c.startsWith('cloudformation create-stack')));
});

test('a domain without a zone or certificate is refused, since the stack would ignore it', () => {
  assert.ok(validateSettings({ ...defaultSettings, parameters: { ...defaultSettings.parameters, DomainName: 'arbor.studio.example' } })
    .some((p) => p.includes('without either the stack ignores the domain')));
});

test('switching to restore after a new database was made stops instead of silently keeping it', async () => {
  freshAccount(); writeSettings();
  const pkg = sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc');
  assert.equal((await run(['deploy', pkg])).code, 0);
  writeSettings({ DatabaseSetup: 'restore', RestoreDumpKey: 'transfer/arbor-to-aws.dump' });
  const result = await run(['deploy', pkg]);
  assert.equal(result.code, 3, result.out);
  assert.match(result.out, /a restore only loads into an empty one/);
});

test('settings without credentials stops for a person instead of writing a file without agent access', async () => {
  rmSync(path.join(dir, 'settings.json'), { force: true });
  freshAccount({ noCredentials: true });
  const result = await run(['settings']);
  assert.equal(result.code, 3, result.out);
  assert.match(result.out, /credentials/);
});

test('the build instructions are valid YAML for CodeBuild', () => {
  // CodeBuild refuses the whole buildspec when a plain list item contains ": " (it reads a mapping),
  // which only shows up on a real build. Plain items must avoid it, or be quoted.
  const lines = template.split('\n');
  const start = lines.findIndex((l) => /^\s+BuildSpec: \|$/.test(l));
  assert.ok(start > 0, 'BuildSpec block not found');
  const indent = lines[start + 1].match(/^\s*/)[0].length;
  const block = lines.slice(start + 1).filter((l, i, all) => all.slice(0, i + 1).every((x) => !x.trim() || x.match(/^\s*/)[0].length >= indent));
  const plainItems = block.filter((l) => /^\s*- (?!['"])/.test(l));
  assert.ok(plainItems.length > 5, 'expected build commands');
  for (const item of plainItems) assert.ok(!/: /.test(item), `plain YAML list item with ": " (quote it or avoid it): ${item.trim()}`);
});

test('a package that changes the template applies it before building, so its build steps are used', async () => {
  freshAccount(); writeSettings();
  assert.equal((await run(['deploy', sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc')])).code, 0);
  patch({ calls: [] });
  const next = await run(['deploy', sourcePackage('arbor-source-handoff-01-fff03000.zip', 'fff03000aaaabbbbcccc')]);
  assert.equal(next.code, 0, next.out);
  const calls = state().calls;
  const templateFirst = calls.indexOf('cloudformation update-stack');
  assert.ok(templateFirst >= 0 && templateFirst < calls.indexOf('codebuild start-build'), calls.join('\n'));
  assert.match(next.out, /the template from this package first \(keeping handoff-01-ddd01988\)/);
  assert.equal(state().stack.params.ImageTag, 'handoff-01-fff03000');

  patch({ calls: [] });
  assert.equal((await run(['deploy', sourcePackage('arbor-source-handoff-01-fff03000.zip', 'fff03000aaaabbbbcccc')])).code, 0);
  assert.equal(state().calls.filter((c) => c === 'cloudformation update-stack').length, 1, 'same template: no extra update');
});

test('a package is deployed by its own copy of the tool, with this folder\'s settings', async () => {
  freshAccount(); writeSettings();
  const file = path.join(dir, 'arbor-source-handoff-01-abc12345.zip');
  writeFileSync(file, zip([
    { name: 'arbor/deploy/aws/arbor-aws.mjs', text: "console.log('packaged tool:', process.argv.slice(2)[0], process.env.ARBOR_AWS_SETTINGS); process.exitCode = 3;", deflate: true },
    { name: 'arbor/deploy/aws/arbor.yaml', text: template, deflate: true },
    { name: 'arbor/VERSION.txt', text: 'Version label: handoff-01\nCommit: abc12345ffff\n', deflate: true },
  ]));
  const result = await run(['deploy', file]);
  assert.equal(result.code, 3, result.out);
  assert.match(result.out, /continuing with that one/);
  assert.match(result.out, new RegExp(`packaged tool: deploy ${path.join(dir, 'settings.json').replace(/[.\\]/g, '\\$&')}`));
  assert.ok(!state().calls.some((c) => c.startsWith('cloudformation')), 'this folder\'s tool hands over before touching AWS');
});

test('the hand-over and the start check work when the temp folder or project folder is behind a symlink, as on a Mac', async () => {
  freshAccount(); writeSettings();
  const real = mkdtempSync(path.join(tmpdir(), 'arbor-real-')), linked = path.join(dir, 'linked-tmp');
  symlinkSync(real, linked);
  try {
    // The real tool, changed by one comment so this folder's copy hands over to it.
    const file = path.join(dir, 'arbor-source-handoff-01-abc12346.zip');
    writeFileSync(file, zip([
      { name: 'arbor/deploy/aws/arbor-aws.mjs', text: `${readFileSync(tool, 'utf8')}\n// packaged copy\n`, deflate: true },
      { name: 'arbor/deploy/aws/arbor.yaml', text: template, deflate: true },
      { name: 'arbor/VERSION.txt', text: 'Version label: handoff-01\nCommit: abc12346ffff\n', deflate: true },
    ]));
    const result = await run(['deploy', file], '', undefined, { TMPDIR: linked });
    assert.match(result.out, /continuing with that one/);
    assert.ok(result.out.split('continuing with that one')[1].trim().length > 0, `the packaged tool printed nothing:\n${result.out}`);
    const viaLink = await run(['help'], '', undefined, {}, path.join(linked, 'arbor-aws.mjs'), real);
    assert.match(viaLink.out, /ARBOR on AWS\. Usage/);
  } finally { rmSync(real, { recursive: true, force: true }); }
});

test('settings on a new computer start from the running site, not from defaults', async () => {
  freshAccount(); writeSettings({ EmailEnabled: 'false', DomainName: '' });
  assert.equal((await run(['deploy', sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc')])).code, 0);
  const live = state(); live.stack.params.EmailProvider = 'brevo'; live.stack.params.EmailFrom = 'hello@studio.example'; patch({ stack: live.stack });
  rmSync(path.join(dir, 'settings.json'), { force: true });
  const created = await run(['settings']);
  assert.match(created.out, /already running, so its current settings were copied in/);
  const saved = JSON.parse(readFileSync(path.join(dir, 'settings.json'), 'utf8'));
  assert.equal(saved.parameters.EmailFrom, 'hello@studio.example');
  assert.equal(saved.parameters.StudioContactEmail, 'owner@studio.example');
});

test('email can only be switched on with real sender, reply-to and contact addresses', () => {
  const p = { ...defaultSettings.parameters, EmailEnabled: 'true', EmailFrom: '', EmailReplyTo: 'desk@studio.example', StudioContactEmail: 'desk@studio.example' };
  assert.ok(validateSettings({ ...defaultSettings, parameters: p }).some((x) => x.includes('EmailFrom')));
  assert.deepEqual(validateSettings({ ...defaultSettings, parameters: { ...p, EmailFrom: 'hello@studio.example' } }), []);
});

test('a Stripe key without its webhook secret is saved but does not restart the app into a crash', async () => {
  freshAccount({ secrets: { 'arn:secret:arbor/integrations': { value: '{}', created: '2026-01-01T00:00:00Z', changed: '2026-01-01T00:00:00Z' },
    'arn:secret:arbor/access-card-hash-key': { value: 'generated'.repeat(8), created: '2026-01-01T00:00:00Z', changed: '2026-01-01T00:00:00Z' } } });
  writeSettings();
  assert.equal((await run(['deploy', sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc')])).code, 0);
  patch({ calls: [] });
  const key = await run(['secret', 'STRIPE_TEST_SECRET_KEY'], 'sk_test_123\n');
  assert.equal(key.code, 0, key.out);
  assert.match(key.out, /Not restarting yet/);
  assert.ok(!state().calls.some((c) => c.includes("'restart'")));
  assert.equal((await run(['secret', 'STRIPE_STUDIO_WEBHOOK_SECRET'], 'not-a-secret\n')).code, 1);
  assert.equal((await run(['secret', 'STRIPE_TEST_SECRET_KEY'], 'pk_test_publishable\n')).code, 1, 'a publishable key would crash the app');
  const both = await run(['secret', 'STRIPE_STUDIO_WEBHOOK_SECRET'], 'whsec_123\n');
  assert.equal(both.code, 0, both.out);
  assert.ok(state().calls.includes("ssm send-command arbor 'restart'"));
});

test('server logs reads the app output from CloudWatch, and a stuck update is not met with delete advice', async () => {
  freshAccount(); writeSettings();
  assert.equal((await run(['deploy', sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc')])).code, 0);
  patch({ appLogs: [{ timestamp: Date.now() - 1000, message: 'Notification provider account failure (HTTP 401)' }] });
  const logs = await run(['server', 'logs', '50']);
  assert.equal(logs.code, 0, logs.out);
  assert.match(logs.out, /Notification provider account failure/);
  // After a long crash loop, the newest lines still come back, not the oldest 10,000 of the day.
  const crashes = Array.from({ length: 10050 }, (_, i) => ({ timestamp: Date.now() - 5 * 3600e3 + i, message: `old crash ${i}` }));
  patch({ appLogs: [...crashes, { timestamp: Date.now() - 2000, message: 'Listening on port 8080' }] });
  const recent = await run(['server', 'logs', '20']);
  assert.match(recent.out, /Listening on port 8080/);
  assert.doesNotMatch(recent.out, /old crash/);
  patch({ stack: { ...state().stack, status: 'UPDATE_ROLLBACK_FAILED' } });
  const stuck = await run(['deploy', sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc')]);
  assert.equal(stuck.code, 3, stuck.out);
  assert.match(stuck.out, /Continue update rollback/);
  assert.doesNotMatch(stuck.out, /deletes it/);
});

test('a straight apostrophe in a studio setting is refused before it can break the server settings file', () => {
  const bad = validateSettings({ ...defaultSettings, parameters: { ...defaultSettings.parameters, EmailFromName: "Steph's Studio" } });
  assert.ok(bad.some((x) => x.includes('typographic apostrophe')), bad.join(' | '));
  assert.deepEqual(validateSettings({ ...defaultSettings, parameters: { ...defaultSettings.parameters, EmailFromName: 'Steph’s Studio' } }), []);
});

test('moving the RIT records with email already on is stopped before the first rollout', async () => {
  freshAccount(); writeSettings({ DatabaseSetup: 'restore', RestoreDumpKey: 'transfer/arbor-to-aws.dump', EmailEnabled: 'true', EmailFrom: 'hello@studio.example', EmailReplyTo: 'desk@studio.example' });
  const r = await run(['deploy', sourcePackage('arbor-source-handoff-01-ddd01988.zip', 'ddd01988aaaabbbbcccc')]);
  assert.equal(r.code, 3, r.out);
  assert.match(r.out, /would be sent as soon as the site starts/);
});

test('a gateway list or SendGrid key the app would refuse to start with is refused before it is saved', () => {
  const good = JSON.stringify([{ id: 'orange-pi-01', name: 'Front desk Pi', secret: 'a'.repeat(64) }]);
  assert.doesNotThrow(() => checkGatewayList(good));
  for (const bad of ['{"id":"orange-pi-01"}', '[{"id":"orange-pi-01","name":"Pi","secret":"short"}]', '[{"id":"a b","name":"Pi","secret":"' + 'a'.repeat(40) + '"}]',
    JSON.stringify([{ id: 'x', name: 'A', secret: 'a'.repeat(40) }, { id: 'x', name: 'B', secret: 'b'.repeat(40) }]), 'not json'])
    assert.throws(() => checkGatewayList(bad), /ACCESS_SETUP_GATEWAYS_JSON/, bad);
  const ec = generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
  const der = ec.publicKey.export({ type: 'spki', format: 'der' }).toString('base64');
  assert.doesNotThrow(() => checkSendGridKey(der));
  // A PEM key (several lines) is saved as the same one-line base64 SendGrid shows.
  assert.equal(checkSendGridKey(ec.publicKey.export({ type: 'spki', format: 'pem' })), der);
  assert.equal(checkSendGridKey(der), der);
  assert.throws(() => checkSendGridKey(ec.privateKey.export({ type: 'pkcs8', format: 'pem' })), /SENDGRID_WEBHOOK_PUBLIC_KEY/);
  assert.throws(() => checkSendGridKey('SG.not-a-key'), /SENDGRID_WEBHOOK_PUBLIC_KEY/);
  const rsa = generateKeyPairSync('rsa', { modulusLength: 2048 }).publicKey.export({ type: 'spki', format: 'pem' });
  assert.throws(() => checkSendGridKey(rsa), /SENDGRID_WEBHOOK_PUBLIC_KEY/);
});
