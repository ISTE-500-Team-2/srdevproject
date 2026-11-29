// ARBOR on AWS, run from your computer: set up, release, check and operate the CloudFormation
// stack in deploy/aws/arbor.yaml. Written so an AI agent can run every step without a person,
// and stops with "NEEDS A PERSON" where only a person can act (accounts, decisions, data from RIT).
//
//   npm run aws -- help
//
// It uses the AWS CLI v2 with your current credentials (AWS_PROFILE, or keys). Every command checks
// where things stand first, so rerunning one is always safe. It never prints secret values.
// Exit codes: 0 done, 1 failed, 3 a person needs to act (the message says what).
import { spawnSync } from 'node:child_process';
import { createPublicKey } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { createInterface } from 'node:readline';
import { inflateRawSync } from 'node:zlib';
import { setTimeout as delay } from 'node:timers/promises';
import { fileURLToPath, pathToFileURL } from 'node:url';
import path from 'node:path';

const root = fileURLToPath(new URL('../../', import.meta.url));
const settingsPath = process.env.ARBOR_AWS_SETTINGS || path.join(root, '.local', 'aws', 'settings.json');
const pollMs = Number(process.env.ARBOR_AWS_POLL_MS || 15000);
const awsCli = process.env.ARBOR_AWS_CLI || 'aws';

/** A stop that only a person can resolve: exit code 3 and a plain instruction. */
export class NeedsPerson extends Error {}
class Failed extends Error {}

/** Stack parameters a settings file may set. The rest are managed by commands or kept as they are. */
export const SETTING_KEYS = ['DatabaseSetup', 'RestoreDumpKey', 'DomainName', 'HostedZoneId', 'CertificateArn',
  'AppTimeZone', 'StudioContactEmail', 'StudioContactPhone', 'EmailEnabled', 'EmailProvider', 'EmailFrom', 'EmailReplyTo',
  'EmailFromName', 'EmailPostalAddress', 'InstanceType', 'DatabaseInstanceClass', 'DatabaseStorageGiB',
  'DatabaseMultiAz', 'BackupRetentionDays', 'DeletionProtection', 'AlertEmail', 'RolePermissionsBoundary'];
export const INTEGRATION_KEYS = ['SENDGRID_API_KEY', 'SENDGRID_WEBHOOK_PUBLIC_KEY', 'BREVO_API_KEY', 'BREVO_WEBHOOK_TOKEN', 'STRIPE_TEST_SECRET_KEY',
  'STRIPE_STUDIO_WEBHOOK_SECRET', 'ACCESS_SETUP_GATEWAYS_JSON'];
const SERVER_COMMANDS = ['status', 'logs', 'restart', 'backup', 'check-migrations', 'migrate', 'promote-owner'];

export const defaultSettings = {
  stack: 'arbor',
  region: 'us-east-1',
  cloudFormationRoleArn: '',
  parameters: {
    DatabaseSetup: 'new', RestoreDumpKey: '',
    DomainName: '', HostedZoneId: '', CertificateArn: '',
    AppTimeZone: 'America/New_York',
    StudioContactEmail: '', StudioContactPhone: '',
    EmailEnabled: 'false', EmailProvider: 'brevo', EmailFrom: '', EmailReplyTo: '', EmailFromName: 'The Crafty Studio',
    EmailPostalAddress: '1449 Wiseburg Road, White Hall, Maryland 21161',
    DeletionProtection: 'true', AlertEmail: '', RolePermissionsBoundary: '',
  },
};

const say = (message = '') => console.log(message);
const step = (message) => console.log(`\n▸ ${message}`);

// ------------------------------------------------------------------ settings

export function validateSettings(settings) {
  const problems = [];
  if (!/^[a-z][a-z0-9-]{0,20}$/.test(settings.stack ?? '')) problems.push('stack: lowercase letters, digits and dashes, starting with a letter (max 21)');
  if (!/^[a-z]{2}-[a-z]+-\d$/.test(settings.region ?? '')) problems.push('region: e.g. us-east-1');
  if (settings.cloudFormationRoleArn && !/^arn:aws[a-z-]*:iam::\d{12}:role\/.+/.test(settings.cloudFormationRoleArn))
    problems.push('cloudFormationRoleArn: an IAM role ARN, or empty');
  const p = settings.parameters ?? {};
  if (Boolean(settings.cloudFormationRoleArn) !== Boolean(p.RolePermissionsBoundary))
    problems.push('cloudFormationRoleArn and parameters.RolePermissionsBoundary go together: both from the agent-access stack outputs, or both empty');
  for (const key of Object.keys(p)) if (!SETTING_KEYS.includes(key)) problems.push(`parameters.${key}: not a setting (allowed: ${SETTING_KEYS.join(', ')})`);
  for (const key of Object.keys(p)) if (typeof p[key] !== 'string') problems.push(`parameters.${key}: must be a string, e.g. "true" or "20"`);
  if (p.DatabaseSetup && !['new', 'restore'].includes(p.DatabaseSetup)) problems.push('parameters.DatabaseSetup: "new" or "restore"');
  if (p.DatabaseSetup === 'restore' && !/^transfer\/[A-Za-z0-9._/-]+$/.test(p.RestoreDumpKey ?? ''))
    problems.push('parameters.RestoreDumpKey: transfer/<file> (from npm run aws -- upload-dump)');
  if (p.HostedZoneId && !p.DomainName) problems.push('parameters.HostedZoneId needs DomainName');
  if (p.DomainName && !p.HostedZoneId && !p.CertificateArn)
    problems.push('parameters.DomainName needs HostedZoneId (DNS in Route 53) or CertificateArn (a certificate made in us-east-1); without either the stack ignores the domain');
  if (p.CertificateArn && !p.DomainName) problems.push('parameters.CertificateArn needs DomainName');
  if (p.DomainName && (p.HostedZoneId || p.CertificateArn) && settings.region !== 'us-east-1' && !p.CertificateArn)
    problems.push('region: a certificate made by the stack needs us-east-1 (or give CertificateArn from us-east-1)');
  if (p.EmailProvider !== undefined && !['sendgrid', 'brevo'].includes(p.EmailProvider)) problems.push('parameters.EmailProvider: "sendgrid" or "brevo"');
  for (const key of ['AppTimeZone', 'StudioContactEmail', 'StudioContactPhone', 'EmailFrom', 'EmailReplyTo', 'EmailFromName', 'EmailPostalAddress'])
    if (String(p[key] ?? '').includes("'")) problems.push(`parameters.${key}: use a typographic apostrophe (’) instead of a straight one ('); the server's settings file can't hold that character`);
  const address = /^[^\s@<>]+@[^\s@<>]+\.[^\s@<>]+$/;
  if (p.EmailEnabled === 'true')
    for (const key of ['EmailFrom', 'EmailReplyTo', 'StudioContactEmail'])
      if (!address.test(p[key] ?? '')) problems.push(`parameters.${key}: an email address is needed before EmailEnabled is "true"`);
  for (const key of ['EmailEnabled', 'DeletionProtection', 'DatabaseMultiAz'])
    if (p[key] !== undefined && !['true', 'false'].includes(p[key])) problems.push(`parameters.${key}: "true" or "false"`);
  return problems;
}

function loadSettings() {
  if (!existsSync(settingsPath))
    throw new Failed(`No settings file yet. Run: npm run aws -- settings   (creates ${path.relative(root, settingsPath)})`);
  let settings;
  try { settings = JSON.parse(readFileSync(settingsPath, 'utf8')); } catch (error) { throw new Failed(`${settingsPath} is not valid JSON: ${error.message}`); }
  const problems = validateSettings(settings);
  if (problems.length) throw new Failed(`Fix ${path.relative(root, settingsPath)}:\n  - ${problems.join('\n  - ')}`);
  return settings;
}

// ------------------------------------------------------------------ AWS CLI

/** Hand a secret to the AWS CLI through a private temporary file, never a command-line argument. */
function withSecretFile(value, use) {
  const dir = mkdtempSync(path.join(tmpdir(), 'arbor-aws-'));
  const file = path.join(dir, 'value');
  // The AWS CLI takes file://<plain path> (file://C:\\... on Windows), not a file URL.
  try { writeFileSync(file, value, { mode: 0o600 }); return use(`file://${file}`); }
  finally { rmSync(dir, { recursive: true, force: true }); }
}

function makeAws(settings) {
  return Object.assign(aws, { settings });
  function aws(args, { input, json = true, allowFail = false } = {}) {
    const result = spawnSync(awsCli, [...args, '--region', settings.region, '--output', 'json', '--no-cli-pager'],
      { encoding: 'utf8', input, maxBuffer: 64 * 1024 * 1024 });
    if (result.error) throw new Failed('The AWS CLI is not installed or not on PATH. Install AWS CLI v2: https://docs.aws.amazon.com/cli/latest/userguide/getting-started-install.html');
    if (result.status !== 0) {
      const message = (result.stderr || result.stdout).trim();
      if (allowFail) return { failed: message };
      explainOrganizationBlock(message, settings);
      throw new Failed(`aws ${args.slice(0, 2).join(' ')} failed:\n${message}`);
    }
    return json && result.stdout.trim() ? JSON.parse(result.stdout) : result.stdout;
  };
}

function identity(aws) {
  const who = aws(['sts', 'get-caller-identity'], { allowFail: true });
  if (who.failed) throw new NeedsPerson(`AWS credentials are missing or expired (${who.failed.split('\n').pop()}).\nA person signs in (aws sso login, or aws configure with an access key) and sets AWS_PROFILE if needed.`);
  return who;
}

/** An organization rule (service control policy) refusing a call is a person's problem, usually a region lock. */
function explainOrganizationBlock(message, settings) {
  if (!/explicit deny in a service control policy/.test(message)) return;
  throw new NeedsPerson(`AWS refused a call in region ${settings.region} because the account's organization blocks it there (a service control policy):
${message.split('\n').filter(Boolean).pop()}
Most often the organization allows only certain regions. A person opens the AWS console for this account and notes the region it allows (top right). Then set "region" in .local/aws/settings.json to it. The arbor-agent-access stack must be in that same region.`);
}

/** The region the person's AWS profile or environment names, if any. */
function profileRegion() {
  const fromEnv = process.env.AWS_REGION || process.env.AWS_DEFAULT_REGION;
  if (fromEnv) return fromEnv;
  const result = spawnSync(awsCli, ['configure', 'get', 'region'], { encoding: 'utf8' });
  const region = result.status === 0 ? result.stdout.trim() : '';
  return /^[a-z]{2}-[a-z]+-\d$/.test(region) ? region : undefined;
}

/** The region's managed prefix list of CloudFront's origin-facing addresses, for the load balancer's firewall. */
function cloudFrontPrefixList(aws) {
  const found = aws(['ec2', 'describe-managed-prefix-lists', '--filters', 'Name=prefix-list-name,Values=com.amazonaws.global.cloudfront.origin-facing']);
  const id = found.PrefixLists?.[0]?.PrefixListId;
  if (!id) throw new Failed(`No CloudFront prefix list (com.amazonaws.global.cloudfront.origin-facing) in ${aws.settings.region}.`);
  return id;
}

/** Run a package's copy of this tool with this folder's settings, and return its exit code. */
function runPackagedTool(source, args) {
  // realpath: on a Mac the temp folder is behind a symlink (/var -> /private/var), and the start check below compares real paths.
  const dir = mkdtempSync(path.join(realpathSync(tmpdir()), 'arbor-tool-'));
  try {
    const file = path.join(dir, 'arbor-aws.mjs');
    writeFileSync(file, source);
    const result = spawnSync(process.execPath, [file, ...args], { stdio: 'inherit',
      env: { ...process.env, ARBOR_AWS_SETTINGS: settingsPath, ARBOR_AWS_HANDED_OVER: '1' } });
    return result.status ?? 1;
  } finally { rmSync(dir, { recursive: true, force: true }); }
}

/** The app's own output (errors, email, payments) is in CloudWatch, not on the server: print the newest lines. */
function appLogs(aws, stack, settings, lines) {
  const group = stack.outputs.AppLogGroup || `/arbor/${settings.stack}/app`;
  // CloudWatch returns the oldest lines first and stops at --max-items, so a long crash loop over a
  // whole day would hide the newest lines. Look back only as far as needed to fill the request.
  const cap = 10000;
  let found;
  for (const hours of [0.25, 1, 6, 24]) {
    const wider = aws(['logs', 'filter-log-events', '--log-group-name', group, '--start-time', String(Date.now() - hours * 3600e3), '--max-items', String(cap)], { allowFail: true });
    // A window that fills the cap is missing its newest lines: keep the narrower, complete one.
    if (found && !wider.failed && (wider.events ?? []).length >= cap) break;
    found = wider;
    if (found.failed || (found.events ?? []).length >= lines) break;
  }
  if (found.failed) throw new Failed(`Couldn't read the app's logs in ${group}:\n${found.failed}`);
  const events = (found.events ?? []).sort((a, b) => a.timestamp - b.timestamp).slice(-lines);
  if (!events.length) say(`No app log lines in ${group} in the last 24 hours.`);
  for (const e of events) say(`${new Date(e.timestamp).toISOString().slice(0, 19).replace('T', ' ')}  ${e.message.trimEnd()}`);
  say(`\n(The last ${events.length} lines, CloudWatch log group ${group}.)`);
  return 0;
}

/** The email service the settings choose, with the names of its keys. */
function emailService(p) {
  return p.EmailProvider === 'brevo'
    ? { name: 'Brevo', key: 'BREVO_API_KEY', webhookKey: 'BREVO_WEBHOOK_TOKEN' }
    : { name: 'SendGrid', key: 'SENDGRID_API_KEY', webhookKey: 'SENDGRID_WEBHOOK_PUBLIC_KEY' };
}

/** A stack's outputs when credentials and the stack exist; otherwise nothing, without failing. */
function describeStackQuietly(settings, name) {
  const aws = makeAws(settings);
  identity(aws); // missing credentials stop here with NEEDS A PERSON
  try { return describeStack(aws, name); } catch (error) { if (error instanceof NeedsPerson) throw error; return null; }
}

function describeStack(aws, name) {
  const found = aws(['cloudformation', 'describe-stacks', '--stack-name', name], { allowFail: true });
  if (found.failed) { if (/does not exist/.test(found.failed)) return null; explainOrganizationBlock(found.failed, aws.settings); throw new Failed(found.failed); }
  const stack = found.Stacks[0];
  stack.outputs = Object.fromEntries((stack.Outputs ?? []).map((o) => [o.OutputKey, o.OutputValue]));
  stack.params = Object.fromEntries((stack.Parameters ?? []).map((p) => [p.ParameterKey, p.ParameterValue]));
  return stack;
}

const stable = (status) => !/_IN_PROGRESS$/.test(status);
const broken = (status) => ['ROLLBACK_COMPLETE', 'ROLLBACK_FAILED', 'DELETE_FAILED', 'UPDATE_ROLLBACK_FAILED', 'CREATE_FAILED'].includes(status);

/** Poll until the stack settles. Prints each change and, on failure, the reasons CloudFormation gives. */
async function waitStack(aws, name, since, success) {
  let last = '';
  const seen = new Set();
  for (let waited = 0; waited < 3 * 60 * 60 * 1000; waited += pollMs) {
    const stack = describeStack(aws, name);
    if (!stack) throw new Failed(`Stack ${name} disappeared.`);
    if (stack.StackStatus !== last) { say(`  ${new Date().toISOString().slice(11, 19)} ${stack.StackStatus}`); last = stack.StackStatus; }
    const events = aws(['cloudformation', 'describe-stack-events', '--stack-name', name], { allowFail: true }).StackEvents ?? [];
    for (const e of events.reverse()) {
      if (new Date(e.Timestamp) < since || seen.has(e.EventId)) continue;
      seen.add(e.EventId);
      if (/FAILED$/.test(e.ResourceStatus) && e.ResourceStatusReason) say(`    ${e.LogicalResourceId}: ${e.ResourceStatusReason}`);
      else if (/COMPLETE$/.test(e.ResourceStatus) && e.ResourceType !== 'AWS::CloudFormation::Stack') say(`    ${e.LogicalResourceId} ${e.ResourceStatus.toLowerCase().replace(/_/g, ' ')}`);
    }
    if (stable(stack.StackStatus)) {
      if (success === null || stack.StackStatus === success) return stack;
      throw new Failed(`The stack ended in ${stack.StackStatus}. The reasons are printed above (AWS-DEPLOYMENT.md §15 explains common ones). Nothing else was changed.`);
    }
    await delay(pollMs);
  }
  throw new Failed('Gave up waiting after 3 hours. Check the stack in the CloudFormation console.');
}

/**
 * The stack template travels with the release: deploy uses the copy inside the source package, so
 * the template always matches the code it runs; a rollback keeps the template already deployed.
 */
function templateFrom(pkg) {
  const text = readZipEntry(pkg, 'deploy/aws/arbor.yaml');
  if (!text) throw new Failed(`${pkg} has no deploy/aws/arbor.yaml, so it predates AWS hosting. Make a package from a newer commit.`);
  const dir = mkdtempSync(path.join(tmpdir(), 'arbor-template-'));
  const file = path.join(dir, 'arbor.yaml');
  writeFileSync(file, text);
  process.once('exit', () => rmSync(dir, { recursive: true, force: true }));
  return { text, args: ['--template-body', `file://${file}`], summary: ['--template-body', `file://${file}`] };
}
const previousTemplate = (settings) => ({ args: ['--use-previous-template'], summary: ['--stack-name', settings.stack] });

function parameterList(aws, stack, overrides, template) {
  const keys = aws(['cloudformation', 'get-template-summary', ...template.summary]).Parameters.map((p) => p.ParameterKey);
  return keys.flatMap((key) => {
    if (Object.hasOwn(overrides, key)) return [{ ParameterKey: key, ParameterValue: overrides[key] }];
    if (key === 'CloudFrontPrefixList' && !stack?.params?.CloudFrontPrefixList) return [{ ParameterKey: key, ParameterValue: cloudFrontPrefixList(aws) }];
    if (stack && Object.hasOwn(stack.params, key)) return [{ ParameterKey: key, UsePreviousValue: true }];
    return []; // the template default
  });
}

async function changeStack(aws, settings, stack, overrides, what, template) {
  const since = new Date(Date.now() - 5000);
  const common = ['--stack-name', settings.stack, ...template.args,
    '--parameters', JSON.stringify(parameterList(aws, stack, overrides, template)),
    '--capabilities', 'CAPABILITY_IAM', 'CAPABILITY_NAMED_IAM',
    ...(settings.cloudFormationRoleArn ? ['--role-arn', settings.cloudFormationRoleArn] : [])];
  if (!stack) {
    step(`Creating stack ${settings.stack}: ${what} (about 10 minutes)`);
    aws(['cloudformation', 'create-stack', ...common, '--tags', `Key=app,Value=arbor`]);
    return waitStack(aws, settings.stack, since, 'CREATE_COMPLETE');
  }
  step(`Updating stack ${settings.stack}: ${what}`);
  const result = aws(['cloudformation', 'update-stack', ...common], { allowFail: true });
  if (result.failed) {
    if (/No updates are to be performed/.test(result.failed)) { say('  Already up to date.'); return describeStack(aws, settings.stack); }
    throw new Failed(result.failed);
  }
  return waitStack(aws, settings.stack, since, 'UPDATE_COMPLETE');
}

// ------------------------------------------------------------------ source package

/** Read one file from a zip (stored or deflated) without unzip, which Windows may not have. */
export function readZipEntry(file, suffix) {
  const zip = readFileSync(file);
  let end = zip.length - 22;
  while (end >= 0 && zip.readUInt32LE(end) !== 0x06054b50) end--;
  if (end < 0) throw new Failed(`${file} is not a zip file.`);
  let at = zip.readUInt32LE(end + 16);
  for (let i = 0, n = zip.readUInt16LE(end + 10); i < n; i++) {
    const method = zip.readUInt16LE(at + 10), size = zip.readUInt32LE(at + 20);
    const nameLength = zip.readUInt16LE(at + 28), extra = zip.readUInt16LE(at + 30), comment = zip.readUInt16LE(at + 32);
    const local = zip.readUInt32LE(at + 42);
    const name = zip.toString('utf8', at + 46, at + 46 + nameLength);
    if (name === suffix || name.endsWith(`/${suffix}`)) {
      const start = local + 30 + zip.readUInt16LE(local + 26) + zip.readUInt16LE(local + 28);
      const data = zip.subarray(start, start + size);
      return (method === 8 ? inflateRawSync(data) : data).toString('utf8');
    }
    at += 46 + nameLength + extra + comment;
  }
  return null;
}

/** The release tag CodeBuild will give this package (same rule as its buildspec). */
export function packageTag(file) {
  if (!existsSync(file)) throw new Failed(`No source package at ${file}.`);
  const version = readZipEntry(file, 'VERSION.txt');
  const label = version?.match(/^Version label: (.+)$/m)?.[1]?.trim();
  const commit = version?.match(/^Commit: ([0-9a-f]{8,})$/m)?.[1];
  if (!label || !commit) throw new Failed(`${file} has no VERSION.txt. Make the package with scripts/package-source.sh, not a GitHub download.`);
  return `${label}-${commit.slice(0, 8)}`;
}

async function build(aws, settings, stack, pkg, tag) {
  const repo = `${settings.stack}-app`;
  const existing = aws(['ecr', 'describe-images', '--repository-name', repo, '--image-ids', `imageTag=${tag}`], { allowFail: true });
  if (!existing.failed) { step(`Release ${tag} is already built`); return; }
  step(`Building release ${tag} (2 to 5 minutes)`);
  aws(['s3', 'cp', '--only-show-errors', pkg, `s3://${stack.outputs.SourceBucket}/source/arbor-source.zip`], { json: false });
  const id = aws(['codebuild', 'start-build', '--project-name', stack.outputs.BuildProject]).build.id;
  let phase = '';
  for (;;) {
    await delay(pollMs);
    const b = aws(['codebuild', 'batch-get-builds', '--ids', id]).builds[0];
    if (b.currentPhase !== phase) { phase = b.currentPhase; say(`  ${new Date().toISOString().slice(11, 19)} ${phase}`); }
    if (b.buildStatus === 'IN_PROGRESS') continue;
    if (b.buildStatus === 'SUCCEEDED') {
      const built = b.exportedEnvironmentVariables?.find((v) => v.name === 'TAG')?.value;
      if (built && built !== tag) throw new Failed(`The build made ${built}, expected ${tag}. Was the package changed during the build?`);
      say(`  Built ${tag}`);
      return;
    }
    const log = b.logs?.groupName && b.logs?.streamName
      ? aws(['logs', 'get-log-events', '--log-group-name', b.logs.groupName, '--log-stream-name', b.logs.streamName, '--limit', '40'], { allowFail: true }).events ?? []
      : [];
    throw new Failed(`The build ${b.buildStatus.toLowerCase()}. End of its log:\n${log.map((e) => `  ${e.message.trimEnd()}`).join('\n')}`);
  }
}

// ------------------------------------------------------------------ app server (SSM)

const quote = (s) => `'${String(s).replace(/'/g, `'\\''`)}'`;

/** Run `arbor <args>` as root on the app server through Systems Manager, and show its output. */
async function onServer(aws, stack, args, { quiet = false } = {}) {
  const group = stack.outputs.AppServerGroup;
  if (!group) throw new Failed('There is no app server yet. Run npm run aws -- deploy first.');
  const asg = aws(['autoscaling', 'describe-auto-scaling-groups', '--auto-scaling-group-names', group]).AutoScalingGroups[0];
  const id = asg?.Instances?.find((i) => i.LifecycleState === 'InService' && i.HealthStatus === 'Healthy')?.InstanceId;
  if (!id) throw new Failed('No healthy app server right now (it may be starting). Try again in a few minutes.');
  const line = ['arbor', ...args].map((a, i) => (i ? quote(a) : a)).join(' ');
  if (!quiet) say(`  on ${id}: ${line}`);
  // Stacks from this release run commands through their own document, which allows only the arbor
  // commands; the limited agent access can use nothing else. Older stacks used the general shell one.
  const document = stack.outputs.ToolDocument;
  const command = aws(['ssm', 'send-command', '--instance-ids', id, '--document-name', document ?? 'AWS-RunShellScript',
    '--comment', `arbor-aws ${args[0]}`, '--timeout-seconds', '120',
    '--parameters', JSON.stringify(document ? { command: [args[0]], argument: [args[1] ?? ''] } : { commands: [line], executionTimeout: ['3600'] })]).Command.CommandId;
  for (;;) {
    await delay(Math.min(pollMs, 5000));
    const r = aws(['ssm', 'get-command-invocation', '--command-id', command, '--instance-id', id], { allowFail: true });
    if (r.failed) { if (/InvocationDoesNotExist/.test(r.failed)) continue; throw new Failed(r.failed); }
    if (['Pending', 'InProgress', 'Delayed'].includes(r.Status)) continue;
    const out = `${r.StandardOutputContent ?? ''}${r.StandardErrorContent ?? ''}`.trimEnd();
    if (out && !quiet) say(out.split('\n').map((l) => `  | ${l}`).join('\n'));
    return { ok: r.Status === 'Success', output: out };
  }
}

/** The CloudFront address answers even before a custom domain's DNS points at it. */
const healthUrl = (stack) => `${process.env.ARBOR_AWS_HEALTH_BASE || `https://${stack.outputs.CloudFrontDomain}`}/api/health`;

async function health(stack, attempts = 40) {
  let last = 'no answer';
  for (let i = 0; i < attempts; i++) {
    try {
      const r = await fetch(healthUrl(stack), { signal: AbortSignal.timeout(40000) });
      if (r.ok) return true;
      last = `HTTP ${r.status}`;
    } catch { last = 'no answer'; /* CloudFront may still be spreading the new address */ }
    if (i + 1 < attempts) await delay(Math.min(pollMs, 15000));
  }
  health.last = last;
  return false;
}

// ------------------------------------------------------------------ commands

async function cmdSettings() {
  if (existsSync(settingsPath)) {
    const problems = validateSettings(JSON.parse(readFileSync(settingsPath, 'utf8')));
    say(`Settings: ${settingsPath}\n${problems.length ? `Fix:\n  - ${problems.join('\n  - ')}` : 'They look valid.'}`);
    return problems.length ? 1 : 0;
  }
  const settings = structuredClone(defaultSettings);
  settings.region = profileRegion() ?? settings.region;
  // Limited agent access (agent-access.yaml) leaves its two values in that stack's outputs.
  const access = describeStackQuietly(settings, 'arbor-agent-access');
  if (access?.outputs.CloudFormationRoleArn && access.outputs.RoleBoundaryArn) {
    settings.cloudFormationRoleArn = access.outputs.CloudFormationRoleArn;
    settings.parameters.RolePermissionsBoundary = access.outputs.RoleBoundaryArn;
  }
  // A site that's already running keeps its settings: start from the stack, never from defaults,
  // or the next deploy would switch email off and drop the domain.
  const running = describeStackQuietly(settings, settings.stack);
  const copied = [];
  if (running?.params) for (const key of SETTING_KEYS)
    if (Object.hasOwn(running.params, key) && key !== 'RolePermissionsBoundary') { settings.parameters[key] = running.params[key]; copied.push(key); }
  mkdirSync(path.dirname(settingsPath), { recursive: true });
  writeFileSync(settingsPath, `${JSON.stringify(settings, null, 2)}\n`);
  say(`Region ${settings.region}${profileRegion() ? ' (from your AWS profile)' : ' (the default; your AWS profile sets none)'}.`);
  if (copied.length) say(`Stack ${settings.stack} is already running, so its current settings were copied in (${copied.length} values). Change only what the person asks for.`);
  if (settings.cloudFormationRoleArn) say('Found the arbor-agent-access stack and filled in its role and boundary.');
  else say(`No arbor-agent-access stack in ${settings.region}. If the person created it in another region, set "region" to that one and run settings again after deleting the file.`);
  say(`Created ${settingsPath}. Confirm every value under "parameters" with the person, including the ones already filled in. In particular:
  - parameters.EmailProvider: "brevo" (free plan, 300 emails a day) or "sendgrid" (paid after a trial); the person opens that account
  - parameters.StudioContactEmail, StudioContactPhone, EmailFrom, EmailReplyTo, EmailFromName: the studio's details (EmailFrom must be verified with the email provider)
  - parameters.EmailPostalAddress: printed at the foot of every email (pre-filled with The Crafty Studio's address)
  - parameters.AppTimeZone: the studio's time zone (pre-filled America/New_York)
  - parameters.AlertEmail: who gets health alarms
  - parameters.DomainName (+ HostedZoneId if its DNS is in Route 53, else CertificateArn): or leave blank to use the CloudFront address
  - parameters.DatabaseSetup: "new", or "restore" with RestoreDumpKey to move the RIT records
${settings.cloudFormationRoleArn ? '' : '  - cloudFormationRoleArn and parameters.RolePermissionsBoundary: filled in automatically when the arbor-agent-access stack exists (AWS-DEPLOYMENT.md §2); rerun after deleting this file if you create it later\n'}`.trimEnd());
  return 0;
}

async function cmdCheck() {
  const settings = loadSettings();
  const aws = makeAws(settings);
  const version = spawnSync(awsCli, ['--version'], { encoding: 'utf8' });
  if (version.error) throw new Failed('The AWS CLI is not installed. Install AWS CLI v2.');
  if (!/aws-cli\/2\./.test(`${version.stdout}${version.stderr}`)) throw new Failed(`AWS CLI v2 is needed (found: ${(version.stdout || version.stderr).trim()}).`);
  const who = identity(aws);
  say(`Account ${who.Account} as ${who.Arn}, region ${settings.region}, stack ${settings.stack}`);
  const stack = describeStack(aws, settings.stack);
  if (!stack) { say('No stack yet. Next: npm run aws -- deploy <source package .zip>'); return 0; }
  say(`Stack status: ${stack.StackStatus}; release: ${stack.params.ImageTag || '(none yet: first pass only)'}`);
  if (broken(stack.StackStatus)) throw new NeedsPerson(failedStackAdvice(settings, stack));
  say(stack.params.ImageTag ? `Site: ${stack.outputs.SiteUrl}` : 'Next: npm run aws -- deploy <source package .zip>');
  return 0;
}

function failedStackAdvice(settings, stack) {
  if (stack.StackStatus === 'UPDATE_ROLLBACK_FAILED')
    return `Stack ${settings.stack} is in UPDATE_ROLLBACK_FAILED: an update failed and so did undoing it. The site may still be running, so don't delete anything. ` +
      'A person opens the stack\'s Events tab in the CloudFormation console, fixes the resource named in the last failure (often by deleting a leftover it names, or waiting for a database to finish changing), ' +
      'then chooses Stack actions → Continue update rollback. When it reaches UPDATE_ROLLBACK_COMPLETE, run deploy again.';
  return `Stack ${settings.stack} is in ${stack.StackStatus} and can't be changed. A person deletes it, following ` +
    'AWS-DEPLOYMENT.md §16 "Removing everything" (empty both S3 buckets first; if the database blocks the delete, turn off its ' +
    'deletion protection under RDS → Modify), then the agent reruns deploy. Agents are not allowed to delete stacks.';
}

/**
 * The newest source package (arbor-source-*.zip) in this folder, the folder above it, or next to
 * the project, so `deploy` needs no file name when the package was unzipped where it lies.
 */
export function findPackage(start = process.cwd()) {
  const dirs = [...new Set([start, path.dirname(start), root, path.dirname(path.resolve(root))].map((d) => path.resolve(d)))];
  const found = dirs.flatMap((dir) => {
    try { return readdirSync(dir).filter((f) => /^arbor-source-.+\.zip$/.test(f)).map((f) => path.join(dir, f)); } catch { return []; }
  });
  if (!found.length) throw new Failed('No source package (arbor-source-….zip) found in this folder or the one above it. Give its path: npm run aws -- deploy path/to/the-package.zip');
  return found.sort((a, b) => statSync(b).mtimeMs - statSync(a).mtimeMs)[0];
}

async function cmdDeploy(given) {
  const pkg = given ?? findPackage();
  if (!given) say(`Using the source package ${pkg}`);
  // Each release's tool knows that release's template (new settings, new steps), so a package
  // is always deployed by its own copy of this tool, whatever version this folder holds.
  if (!process.env.ARBOR_AWS_HANDED_OVER) {
    const packaged = readZipEntry(path.resolve(pkg), 'deploy/aws/arbor-aws.mjs');
    if (packaged && packaged !== readFileSync(fileURLToPath(import.meta.url), 'utf8')) {
      say('  The package has its own version of this tool; continuing with that one.');
      return runPackagedTool(packaged, ['deploy', path.resolve(pkg)]);
    }
  }
  const settings = loadSettings();
  const aws = makeAws(settings);
  const tag = packageTag(path.resolve(pkg));
  const template = templateFrom(path.resolve(pkg));
  const who = identity(aws);
  say(`Deploying ${tag} to stack ${settings.stack} in ${settings.region} (account ${who.Account})`);
  const p = settings.parameters;
  if (!settings.cloudFormationRoleArn && /:user\/arbor-agent$/.test(who.Arn))
    throw new Failed('You are signed in as arbor-agent, which can only change the stack through the agent-access role, but "cloudFormationRoleArn" is empty in the settings. Delete .local/aws/settings.json and run: npm run aws -- settings (it reads the role from the arbor-agent-access stack, which must be in the same region).');

  let stack = describeStack(aws, settings.stack);
  if (stack && !stable(stack.StackStatus)) {
    step(`Waiting for the change already in progress (${stack.StackStatus})`);
    stack = await waitStack(aws, settings.stack, new Date(), null);
  }
  if (stack && broken(stack.StackStatus)) throw new NeedsPerson(failedStackAdvice(settings, stack));
  if (!stack) stack = await changeStack(aws, settings, null, { ...p, ImageTag: '' }, 'network, database and build pipeline', template);
  else {
    // The build runs on the stack's own build instructions, so a package that changes the
    // template (build steps, permissions) is applied first, keeping the running release.
    const deployed = aws(['cloudformation', 'get-template', '--stack-name', settings.stack, '--template-stage', 'Original']).TemplateBody;
    if (typeof deployed === 'string' && deployed !== template.text)
      stack = await changeStack(aws, settings, stack, {}, `the template from this package first (keeping ${stack.params.ImageTag || 'no release yet'})`, template);
  }

  await build(aws, settings, stack, path.resolve(pkg), tag);

  const running = stack.params.ImageTag;
  if (running && p.DatabaseSetup === 'restore' && stack.params.DatabaseSetup !== 'restore')
    throw new NeedsPerson('The settings now say DatabaseSetup "restore", but this stack already made a new database, and a restore only loads into an empty one. To move the RIT records, a person deletes this stack (AWS-DEPLOYMENT.md §16, "Removing everything") and the agent deploys again with "restore" set from the start. Otherwise set DatabaseSetup back to "new".');
  if (!running) {
    if (p.DatabaseSetup === 'restore' && p.EmailEnabled === 'true')
      throw new NeedsPerson('The RIT records include emails that were waiting to go out, and with EmailEnabled "true" they would be sent as soon as the site starts. Set EmailEnabled to "false" for the move; a person reviews the waiting emails (AWS-DEPLOYMENT.md §7) before email is turned on.');
    if (p.DatabaseSetup === 'restore') {
      step('Checking what the restore needs');
      // Listing needs no permission to read member data, unlike opening the file.
      const listed = aws(['s3api', 'list-objects-v2', '--bucket', stack.outputs.SourceBucket, '--prefix', p.RestoreDumpKey]);
      if (!(listed.Contents ?? []).some((o) => o.Key === p.RestoreDumpKey)) throw new NeedsPerson(`The database dump isn't uploaded yet (${p.RestoreDumpKey}). A team member exports it from the RIT server (AWS-DEPLOYMENT.md §7); then: npm run aws -- upload-dump <file>`);
      const card = aws(['secretsmanager', 'describe-secret', '--secret-id', stack.outputs.CardKeySecret]);
      if (!card.LastChangedDate || new Date(card.LastChangedDate) - new Date(card.CreatedDate) < 60000)
        throw new NeedsPerson('The card key from the RIT site isn\'t copied yet. A team member copies ACCESS_CARD_HASH_KEY from the RIT server into a file; then: npm run aws -- card-key < that-file. If you already saved it within a minute of this stack being created, save the same key again.');
      say('  Dump uploaded and card key set.');
    }
  } else if (running !== tag) {
    step('Checking for database changes in the new release');
    const check = await onServer(aws, stack, ['check-migrations', tag], { quiet: true });
    if (check.ok) say('  None to apply.');
    else {
      say('  The new release has database changes. Taking a snapshot, then applying them (the site stays up).');
      const migrated = await onServer(aws, stack, ['migrate', tag]);
      if (!migrated.ok) throw new Failed('Applying the database changes failed (output above). Nothing else was changed; the site still runs the old release.');
    }
  }
  const integrations = JSON.parse(aws(['secretsmanager', 'get-secret-value', '--secret-id', stack.outputs.IntegrationsSecret]).SecretString || '{}');
  if (p.EmailEnabled === 'true') {
    const email = emailService(p);
    if (!integrations[email.key]) throw new NeedsPerson(`EmailEnabled is "true" but no ${email.name} key is saved. Get a ${email.name} API key (AWS-DEPLOYMENT.md §9, ${email.name}), then: npm run aws -- secret ${email.key} < key-file`);
  }

  stack = await changeStack(aws, settings, stack, { ...p, ImageTag: tag },
    running ? (running === tag ? 'settings' : `release ${running} → ${tag}`) : 'servers, load balancer and CloudFront (15 to 20 minutes)', template);
  step('Checking the site answers');
  if (!(await health(stack))) throw new Failed(health.last === 'HTTP 504'
    ? 'The stack is up, but CloudFront times out reaching the app (HTTP 504). The app server passed its own checks, so the load balancer is refusing CloudFront: its security group must allow the CloudFront prefix list (AWS-DEPLOYMENT.md §15).'
    : `The stack is up but /api/health doesn't answer yet (${health.last}). CloudFront can take a few more minutes; run npm run aws -- status.`);
  say(`  Healthy. ARBOR ${tag} is live at ${stack.outputs.SiteUrl}`);
  printNextSteps(stack, p, integrations);
  return 0;
}

function printNextSteps(stack, p, integrations) {
  const steps = [];
  if (p.DomainName && !p.HostedZoneId) steps.push(`DNS: add a CNAME from ${p.DomainName} to ${stack.outputs.CloudFrontDomain} at the domain's DNS provider (a person, unless the agent has access there).`);
  const email = emailService(p);
  if (p.EmailEnabled !== 'true' && p.DatabaseSetup === 'restore')
    steps.push('Before email goes on: the moved RIT records include emails that were waiting to go out. A person reviews them and cancels unwanted ones (AWS-DEPLOYMENT.md §7, "Moving the existing records"); ask them to confirm before setting EmailEnabled "true".');
  if (p.EmailEnabled !== 'true') steps.push(`Email (sign-up needs it): a person opens a ${email.name} account and verifies the sender (AWS-DEPLOYMENT.md §9, ${email.name}); save the key with \`npm run aws -- secret ${email.key} < file\`, set EmailEnabled "true" in settings and deploy again.`);
  else if (!integrations[email.webhookKey]) steps.push(email.name === 'Brevo'
    ? `Email delivery tracking: make a random token (openssl rand -hex 32 > brevo-webhook-token.txt), save it with npm run aws -- secret BREVO_WEBHOOK_TOKEN < brevo-webhook-token.txt, then a person adds the transactional webhook ${stack.outputs.SiteUrl}/api/webhooks/brevo in Brevo with that token as Bearer authentication (AWS-DEPLOYMENT.md §9, Brevo)`
    : `Email delivery tracking: in SendGrid, add the event webhook ${stack.outputs.SiteUrl}/api/webhooks/sendgrid with signing on (AWS-DEPLOYMENT.md §9, SendGrid), then save its verification key: npm run aws -- secret SENDGRID_WEBHOOK_PUBLIC_KEY < file`);
  if (p.AlertEmail) steps.push(`Alarms: ${p.AlertEmail} gets an email from AWS Notifications; someone must click "Confirm subscription" in it, or no alarms arrive.`);
  if (p.EmailEnabled === 'true') steps.push('Check email: sign up with a real address and confirm the email arrives. Until then, don\'t treat email as working.');
  if (p.DatabaseSetup === 'new') steps.push(`First administrator${p.EmailEnabled === 'true' ? '' : ', once email works'}: the owner signs up and confirms their email, then: npm run aws -- server promote-owner <their email>. They sign out and back in to get staff tools.`);
  if (steps.length) say(`\nStill to do:\n${steps.map((s) => `  - ${s}`).join('\n')}`);
}

async function cmdStatus() {
  const settings = loadSettings();
  const aws = makeAws(settings);
  identity(aws);
  const stack = describeStack(aws, settings.stack);
  if (!stack) { say(`No stack ${settings.stack} in ${settings.region}.`); return 0; }
  say(`Stack ${settings.stack}: ${stack.StackStatus}\nRelease: ${stack.params.ImageTag || '(none)'}\nSite: ${stack.outputs.SiteUrl ?? '(not yet)'}`);
  for (const key of ['DomainName', 'DatabaseSetup', 'EmailEnabled', 'DeletionProtection']) say(`${key}: ${stack.params[key] || '(blank)'}`);
  if (stack.outputs.SiteUrl) {
    const ok = await health(stack, 1);
    say(`Health: ${ok ? 'ok' : 'NOT answering'}`);
    if (!ok) return 1;
  }
  return 0;
}

async function cmdRollback(given) {
  if (given !== undefined && !/^[A-Za-z0-9._-]{1,128}$/.test(given)) throw new Failed('Usage: npm run aws -- rollback [release tag]. Without a tag it goes back to the release before the current one.');
  const settings = loadSettings();
  const aws = makeAws(settings);
  identity(aws);
  const stack = describeStack(aws, settings.stack);
  if (!stack?.params.ImageTag) throw new Failed('Nothing is deployed yet.');
  let tag = given;
  if (!tag) {
    // Releases in the order they were built; the one before the running release.
    const built = (aws(['ecr', 'describe-images', '--repository-name', `${settings.stack}-app`]).imageDetails ?? [])
      .flatMap((i) => (i.imageTags ?? []).map((t) => ({ tag: t, at: new Date(i.imagePushedAt) })))
      .sort((a, b) => a.at - b.at);
    const current = built.findIndex((i) => i.tag === stack.params.ImageTag);
    tag = current > 0 ? built[current - 1].tag : undefined;
    if (!tag) throw new Failed(`There is no release before ${stack.params.ImageTag} to go back to.`);
    say(`Going back from ${stack.params.ImageTag} to the release before it, ${tag}.`);
  }
  const image = aws(['ecr', 'describe-images', '--repository-name', `${settings.stack}-app`, '--image-ids', `imageTag=${tag}`], { allowFail: true });
  if (image.failed) throw new Failed(`Release ${tag} was never built here.`);
  // Database changes stay: each release runs on the newer schema (AWS-DEPLOYMENT.md §11).
  const done = await changeStack(aws, settings, stack, { ImageTag: tag }, `back to release ${tag}`, previousTemplate(settings));
  say(await health(done) ? `Healthy on ${tag}.` : 'Rolled back, but the health check is not answering yet.');
  return 0;
}

async function cmdServer(args) {
  const [command, ...rest] = args;
  if (!SERVER_COMMANDS.includes(command)) throw new Failed(`Usage: npm run aws -- server <${SERVER_COMMANDS.join('|')}> [argument]`);
  if (command === 'promote-owner' && !/^[^\s@'"\\;]+@[^\s@'"\\;]+\.[^\s@'"\\;]+$/.test(rest[0] ?? '')) throw new Failed('Usage: npm run aws -- server promote-owner <email>');
  if (command === 'logs' && rest[0] && !/^\d{1,5}$/.test(rest[0])) throw new Failed('Usage: npm run aws -- server logs [number of lines]');
  if (['migrate', 'check-migrations'].includes(command) && rest[0] && !/^[A-Za-z0-9._-]{1,128}$/.test(rest[0])) throw new Failed('Give a release tag.');
  const settings = loadSettings();
  const aws = makeAws(settings);
  identity(aws);
  const stack = describeStack(aws, settings.stack);
  if (!stack) throw new Failed('No stack yet.');
  if (command === 'logs') return appLogs(aws, stack, settings, Number(rest[0] || 100));
  const result = await onServer(aws, stack, [command, ...rest.slice(0, 1)]);
  return result.ok ? 0 : 1;
}

async function readSecretInput(label) {
  if (!process.stdin.isTTY) {
    const chunks = [];
    for await (const chunk of process.stdin) chunks.push(chunk);
    return Buffer.concat(chunks).toString('utf8').replace(/\r?\n$/, '');
  }
  process.stdout.write(`Paste ${label}, then press Enter (it won't be shown): `);
  const rl = createInterface({ input: process.stdin, terminal: true });
  rl._writeToOutput = () => {};
  const value = await new Promise((resolve) => rl.once('line', resolve));
  rl.close(); process.stdout.write('\n');
  return value;
}

/** Same rules as the app's deviceAccess.ts, which won't start otherwise. */
export function checkGatewayList(value) {
  const example = '[{"id":"orange-pi-01","name":"Front desk Pi","secret":"..."}] (move_gateway.py gateway-key makes it)';
  let list;
  try { list = JSON.parse(value); } catch { throw new Failed(`ACCESS_SETUP_GATEWAYS_JSON must be JSON, e.g. ${example}`); }
  const bad = !Array.isArray(list) || list.length > 20 || list.some((g) => !g || typeof g.id !== 'string' || !/^[a-zA-Z0-9_-]{1,64}$/.test(g.id)
    || typeof g.name !== 'string' || !g.name.trim() || g.name.length > 100 || typeof g.secret !== 'string' || g.secret.length < 32)
    || new Set(list.map((g) => g.id)).size !== list.length;
  if (bad) throw new Failed(`ACCESS_SETUP_GATEWAYS_JSON must be a list of up to 20 gateways, each with a unique id, a name and a secret of at least 32 characters, e.g. ${example}`);
}

/** Same rule as the app's readSendGridWebhookKey, which won't start otherwise. */
export function checkSendGridKey(value) {
  const text = value.trim();
  let key;
  try {
    if (!text.includes('PRIVATE')) key = text.includes('-----BEGIN') ? createPublicKey(text)
      : createPublicKey({ key: Buffer.from(text, 'base64'), format: 'der', type: 'spki' });
  } catch { /* reported below */ }
  if (!key || key.asymmetricKeyType !== 'ec' || key.asymmetricKeyDetails?.namedCurve !== 'prime256v1')
    throw new Failed("SENDGRID_WEBHOOK_PUBLIC_KEY must be the verification key from SendGrid's signed Event Webhook settings (Settings → Mail Settings → Event Webhook, with Signed Event Webhook on).");
  // The server's settings file holds one value per line, so a PEM key is saved as one line of base64.
  return key.export({ type: 'spki', format: 'der' }).toString('base64');
}

async function cmdSecret(name) {
  if (!INTEGRATION_KEYS.includes(name)) throw new Failed(`Usage: npm run aws -- secret <${INTEGRATION_KEYS.join('|')}> < file-with-the-value`);
  const settings = loadSettings();
  const aws = makeAws(settings);
  identity(aws);
  const stack = describeStack(aws, settings.stack);
  if (!stack) throw new Failed('No stack yet. Run deploy first.');
  let value = await readSecretInput(name);
  if (/^sk_live_|^rk_live_/.test(value)) throw new Failed('That is a live Stripe key. This release takes test keys only.');
  if (name === 'BREVO_WEBHOOK_TOKEN' && value && value.length < 32) throw new Failed('BREVO_WEBHOOK_TOKEN must be at least 32 characters (openssl rand -hex 32).');
  // The app refuses to start on a malformed value, so check it the same way before saving.
  if (name === 'ACCESS_SETUP_GATEWAYS_JSON' && value) checkGatewayList(value);
  if (name === 'SENDGRID_WEBHOOK_PUBLIC_KEY' && value) value = checkSendGridKey(value);
  if (/[\r\n]/.test(value)) throw new Failed(`${name} must be on one line: the server's settings file holds one value per line, and a line break would stop the app from starting.`);
  const current = JSON.parse(aws(['secretsmanager', 'get-secret-value', '--secret-id', stack.outputs.IntegrationsSecret]).SecretString || '{}');
  if (name === 'STRIPE_TEST_SECRET_KEY' && value && !/^(sk|rk)_test_/.test(value)) throw new Failed('STRIPE_TEST_SECRET_KEY is Stripe\'s test secret key, starting with sk_test_ or rk_test_ (Developers → API keys, in test mode), not the publishable pk_test_ key.');
  if (name === 'STRIPE_STUDIO_WEBHOOK_SECRET' && value && !value.startsWith('whsec_')) throw new Failed('STRIPE_STUDIO_WEBHOOK_SECRET is the endpoint\'s signing secret and starts with whsec_.');
  current[name] = value;
  withSecretFile(JSON.stringify(current), (url) => aws(['secretsmanager', 'put-secret-value', '--secret-id', stack.outputs.IntegrationsSecret, '--secret-string', url]));
  say(`Saved ${name} (${value.length} characters).`);
  // The app refuses to start with a Stripe key but no webhook secret, so restarting now would take the site down.
  if (current.STRIPE_TEST_SECRET_KEY && !String(current.STRIPE_STUDIO_WEBHOOK_SECRET ?? '').startsWith('whsec_')) {
    say('Not restarting yet: Stripe needs STRIPE_STUDIO_WEBHOOK_SECRET as well, or the app won\'t start. Save it next (npm run aws -- secret STRIPE_STUDIO_WEBHOOK_SECRET); that restarts the app with both.');
    return 0;
  }
  if (stack.outputs.AppServerGroup) {
    step('Restarting the app so it reads the new value');
    if (!(await onServer(aws, stack, ['restart'])).ok) return 1;
  }
  return 0;
}

async function cmdCardKey(flags) {
  const settings = loadSettings();
  const aws = makeAws(settings);
  identity(aws);
  const stack = describeStack(aws, settings.stack);
  if (!stack) throw new Failed('No stack yet. Run deploy first (it stops before the servers start when the card key is missing).');
  if (stack.params.ImageTag && !flags.includes('--replace-running'))
    throw new NeedsPerson('The site is already running with its card key. Replacing it makes every enrolled card and reader stop working until re-enrolled. Only a person decides that; rerun with --replace-running if they do.');
  // Take just the value from a line copied out of the RIT env file, with or without quotes.
  const value = (await readSecretInput('ACCESS_CARD_HASH_KEY')).trim().replace(/^(export\s+)?ACCESS_CARD_HASH_KEY\s*=\s*/, '').replace(/^(['"])(.*)\1$/, '$2');
  if (value.length < 32) throw new Failed('The card key must be at least 32 characters.');
  withSecretFile(value, (url) => aws(['secretsmanager', 'put-secret-value', '--secret-id', stack.outputs.CardKeySecret, '--secret-string', url]));
  say(`Saved the card key (${value.length} characters).`);
  if (stack.outputs.AppServerGroup) {
    step('Restarting the app so it uses the new card key');
    if (!(await onServer(aws, stack, ['restart'])).ok) return 1;
  }
  return 0;
}

async function cmdUploadDump(file) {
  if (!file || !existsSync(file)) throw new Failed('Usage: npm run aws -- upload-dump <file made with pg_dump -Fc>');
  if (readFileSync(file).subarray(0, 5).toString() !== 'PGDMP') throw new Failed(`${file} is not a pg_dump custom-format file (pg_dump -Fc).`);
  const settings = loadSettings();
  const aws = makeAws(settings);
  identity(aws);
  const stack = describeStack(aws, settings.stack);
  if (!stack) throw new Failed('No stack yet. Run deploy first; it creates the bucket and stops when it needs the dump.');
  const key = `transfer/${path.basename(file).replace(/[^A-Za-z0-9._-]/g, '-')}`;
  aws(['s3', 'cp', '--only-show-errors', file, `s3://${stack.outputs.SourceBucket}/${key}`], { json: false });
  say(`Uploaded to ${key} (deleted automatically after 30 days). In settings set "DatabaseSetup": "restore" and "RestoreDumpKey": "${key}". It holds member data: keep one private copy until the real site is running and checked (it can't be exported again once RIT's server is gone), and delete any others.`);
  return 0;
}

const HELP = `ARBOR on AWS. Usage: npm run aws -- <command>

  settings                 create or check .local/aws/settings.json (the stack's settings)
  check                    credentials, region, stack state and the next step
  deploy [package.zip]     set up or update everything to match the settings and this release
                           (without a path: the newest arbor-source-*.zip here or one folder up)
                           (first time: creates the stack, builds, starts the site; later: builds,
                           applies database changes with a snapshot first, rolls out)
  status                   stack state, running release, site health
  rollback [tag]           go back to the previous release, or to the one named (database changes stay)
  server <command> [arg]   run on the app server: status, logs [N], restart, backup,
                           check-migrations [tag], migrate <tag>, promote-owner <email>
  secret <NAME> < file     save an integration key (${INTEGRATION_KEYS.join(', ')})
  card-key < file          save ACCESS_CARD_HASH_KEY copied from the RIT site (when deploy stops and asks for it)
  upload-dump <file>       upload a pg_dump -Fc file of the RIT database for DatabaseSetup "restore"

Exit codes: 0 done, 1 failed, 3 a person needs to act (the message says what).
Guide: docs/AWS-DEPLOYMENT.md`;

export async function main(argv) {
  const [command, ...args] = argv;
  try {
    switch (command) {
      case 'settings': return await cmdSettings();
      case 'check': return await cmdCheck();
      case 'deploy': return await cmdDeploy(args[0]);
      case 'status': return await cmdStatus();
      case 'rollback': return await cmdRollback(args[0]);
      case 'server': return await cmdServer(args);
      case 'secret': return await cmdSecret(args[0]);
      case 'card-key': return await cmdCardKey(args);
      case 'upload-dump': return await cmdUploadDump(args[0]);
      default: say(HELP); return command && command !== 'help' ? 1 : 0;
    }
  } catch (error) {
    if (error instanceof NeedsPerson) { console.error(`\nNEEDS A PERSON: ${error.message}`); return 3; }
    if (error instanceof Failed) { console.error(`\nFAILED: ${error.message}`); return 1; }
    throw error;
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(realpathSync(path.resolve(process.argv[1]))).href)
  main(process.argv.slice(2)).then((code) => { process.exitCode = code; });
