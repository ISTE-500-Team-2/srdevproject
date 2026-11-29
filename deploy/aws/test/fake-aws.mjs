#!/usr/bin/env node
// A stand-in for the AWS CLI, for testing arbor-aws.mjs without an AWS account. It keeps a small
// model of one account (stack, build, images, secrets, app server) in the JSON file named by
// FAKE_AWS_STATE, logs every call there, and answers the way the real CLI does: JSON on stdout,
// errors on stderr with a nonzero exit.
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { packageTag } from '../arbor-aws.mjs';

const stateFile = process.env.FAKE_AWS_STATE;
const state = JSON.parse(readFileSync(stateFile, 'utf8'));
const argv = process.argv.slice(2);
const save = () => writeFileSync(stateFile, JSON.stringify(state, null, 1));
// Synchronous write: process.exit() right after an async pipe write would cut large output short.
const out = (value) => { save(); writeFileSync(1, typeof value === 'string' ? value : JSON.stringify(value)); process.exit(0); };
const fail = (message, code = 254) => { save(); process.stderr.write(`${message}\n`); process.exit(code); };
const flag = (name) => { const i = argv.indexOf(name); return i < 0 ? undefined : argv[i + 1]; };
const flagList = (name) => { const i = argv.indexOf(name); if (i < 0) return []; const list = []; for (let j = i + 1; j < argv.length && !argv[j].startsWith('--'); j++) list.push(argv[j]); return list; };
const now = () => new Date().toISOString();

if (argv[0] === '--version') { process.stdout.write('aws-cli/2.17.0 Python/3.12 Linux/6 exe/x86_64\n'); process.exit(0); }
const [service, action] = argv;
/** What a send-command runs, the same for the arbor tool document and the old shell one. */
const commandLine = () => {
  const p = JSON.parse(flag('--parameters'));
  return p.commands ? p.commands[0] : ['arbor', `'${p.command[0]}'`, ...(p.argument?.[0] ? [`'${p.argument[0]}'`] : [])].join(' ');
};
state.calls.push([service, action, ...(service === 'ssm' && action === 'send-command' ? [commandLine()] : [])].join(' '));

const templateParams = () => {
  const text = readFileSync(fileURLToPath(new URL('../arbor.yaml', import.meta.url)), 'utf8');
  return text.split('\nParameters:\n')[1].split('\nConditions:')[0].match(/^ {2}[A-Za-z]+(?=:$)/gm).map((s) => s.trim());
};
const event = (logical, status, reason) => state.events.unshift({ EventId: String(Math.random()), Timestamp: now(), LogicalResourceId: logical, ResourceType: logical === state.stack?.name ? 'AWS::CloudFormation::Stack' : 'AWS::Thing', ResourceStatus: status, ...(reason ? { ResourceStatusReason: reason } : {}) });

switch (`${service} ${action}`) {
  case 'configure get':
    if (!state.profileRegion) { save(); process.exit(1); }
    out(`${state.profileRegion}\n`);
    break;
  case 'sts get-caller-identity':
    if (state.noCredentials) fail('Unable to locate credentials. You can configure credentials by running "aws configure".', 253);
    out({ Account: '123456789012', Arn: `arn:aws:iam::123456789012:user/${state.signedInAs ?? 'studio-admin'}`, UserId: 'AIDA' });
    break;
  case 'cloudformation get-template':
    out({ TemplateBody: state.stack.template, StagesAvailable: ['Original', 'Processed'] });
    break;
  case 'cloudformation get-template-summary':
    out({ Parameters: templateParams().map((ParameterKey) => ({ ParameterKey })) });
    break;
  case 'cloudformation describe-stacks': {
    if (state.deniedRegion === flag('--region')) fail('An error occurred (AccessDenied) when calling the DescribeStacks operation: User: arn:aws:iam::123456789012:user/arbor-agent is not authorized to perform: cloudformation:DescribeStacks on resource: arn:aws:cloudformation:us-east-1:123456789012:stack/arbor/* with an explicit deny in a service control policy: arn:aws:organizations::111111111111:policy/o-x/service_control_policy/p-x');
    if (flag('--stack-name') === 'arbor-agent-access') {
      if (!state.agentAccess || (state.agentAccessRegion && flag('--region') !== state.agentAccessRegion)) fail('An error occurred (ValidationError) when calling the DescribeStacks operation: Stack with id arbor-agent-access does not exist');
      out({ Stacks: [{ StackName: 'arbor-agent-access', StackStatus: 'CREATE_COMPLETE', Parameters: [],
        Outputs: Object.entries(state.agentAccess).map(([OutputKey, OutputValue]) => ({ OutputKey, OutputValue })) }] });
    }
    const s = state.stack;
    if (!s) fail(`An error occurred (ValidationError) when calling the DescribeStacks operation: Stack with id ${flag('--stack-name')} does not exist`);
    if (s.next) { s.status = s.next; delete s.next; event(s.name, s.status); }
    const hasImage = Boolean(s.params.ImageTag);
    const outputs = { SourceBucket: 'arbor-sourcebucket-abc', BuildProject: 'arbor-build', IntegrationsSecret: 'arn:secret:arbor/integrations', CardKeySecret: 'arn:secret:arbor/access-card-hash-key',
      ...(hasImage ? { SiteUrl: s.params.DomainName ? `https://${s.params.DomainName}` : 'https://d1.cloudfront.net', CloudFrontDomain: 'd1.cloudfront.net', AppServerGroup: 'arbor-AppServers-1' } : {}),
      ...(state.oldStackWithoutToolDocument ? {} : { ToolDocument: 'arbor-ToolDocument-abc123' }) };
    out({ Stacks: [{ StackName: s.name, StackStatus: s.status,
      Parameters: Object.entries(s.params).map(([ParameterKey, ParameterValue]) => ({ ParameterKey, ParameterValue })),
      Outputs: Object.entries(outputs).map(([OutputKey, OutputValue]) => ({ OutputKey, OutputValue })) }] });
    break;
  }
  case 'cloudformation describe-stack-events':
    out({ StackEvents: state.events });
    break;
  case 'cloudformation create-stack':
  case 'cloudformation update-stack': {
    const list = JSON.parse(flag('--parameters'));
    const params = {};
    for (const p of list) params[p.ParameterKey] = p.UsePreviousValue ? state.stack.params[p.ParameterKey] : p.ParameterValue;
    state.lastRoleArn = flag('--role-arn') ?? null;
    const templateText = argv.includes('--use-previous-template') ? state.stack.template : readFileSync(flag('--template-body').slice('file://'.length), 'utf8');
    state.lastTemplate = argv.includes('--use-previous-template') ? 'previous' : templateText.split('\n').pop();
    if (action === 'create-stack') {
      state.stack = { name: flag('--stack-name'), status: 'CREATE_IN_PROGRESS', next: 'CREATE_COMPLETE', params, template: templateText };
      event('Vpc', 'CREATE_COMPLETE');
      out({ StackId: 'arn:stack/arbor' });
    }
    if (JSON.stringify(params) === JSON.stringify(state.stack.params) && templateText === state.stack.template) fail('An error occurred (ValidationError) when calling the UpdateStack operation: No updates are to be performed.');
    if (state.failNextUpdate) {
      delete state.failNextUpdate;
      state.stack.status = 'UPDATE_IN_PROGRESS'; state.stack.next = 'UPDATE_ROLLBACK_COMPLETE';
      event('AppServers', 'UPDATE_FAILED', 'Received 1 FAILURE signal(s) out of 1. Unable to satisfy 100% MinSuccessfulInstancesPercent requirement');
      out({ StackId: 'arn:stack/arbor' });
    }
    state.stack.params = params; state.stack.template = templateText; state.stack.status = 'UPDATE_IN_PROGRESS'; state.stack.next = 'UPDATE_COMPLETE';
    out({ StackId: 'arn:stack/arbor' });
    break;
  }
  case 's3 cp': {
    const [, , source, dest] = argv.filter((a) => a !== '--only-show-errors');
    const key = dest.replace(/^s3:\/\/[^/]+\//, '');
    state.objects[key] = true;
    if (key === 'source/arbor-source.zip') state.sourceTag = packageTag(source);
    out('');
    break;
  }
  case 's3api list-objects-v2':
    out(Object.keys(state.objects).some((k) => k.startsWith(flag('--prefix'))) ? { Contents: Object.keys(state.objects).filter((k) => k.startsWith(flag('--prefix'))).map((Key) => ({ Key })) } : {});
    break;
  case 'ecr describe-images': {
    if (!flag('--image-ids'))
      out({ imageDetails: state.images.map((t, i) => ({ imageTags: [t], imagePushedAt: new Date(Date.UTC(2026, 10, 1 + i)).toISOString() })) });
    const tag = flag('--image-ids').replace('imageTag=', '');
    if (!state.images.includes(tag)) fail(`An error occurred (ImageNotFoundException): The image with imageId {imageTag:'${tag}'} does not exist`);
    out({ imageDetails: [{ imageTags: [tag] }] });
    break;
  }
  case 'codebuild start-build':
    state.build = { id: `arbor-build:${state.calls.length}`, polls: 0 };
    out({ build: { id: state.build.id } });
    break;
  case 'codebuild batch-get-builds': {
    const b = state.build;
    b.polls++;
    if (b.polls < 2) out({ builds: [{ id: b.id, buildStatus: 'IN_PROGRESS', currentPhase: 'BUILD' }] });
    if (state.failBuild) out({ builds: [{ id: b.id, buildStatus: 'FAILED', currentPhase: 'COMPLETED', logs: { groupName: '/arbor/arbor/build', streamName: 's1' } }] });
    if (!state.images.includes(state.sourceTag)) state.images.push(state.sourceTag);
    out({ builds: [{ id: b.id, buildStatus: 'SUCCEEDED', currentPhase: 'COMPLETED', exportedEnvironmentVariables: [{ name: 'TAG', value: state.sourceTag }] }] });
    break;
  }
  case 'logs get-log-events':
    out({ events: [{ message: 'npm error code ERESOLVE\n' }, { message: 'Phase complete: BUILD State: FAILED\n' }] });
    break;
  case 'secretsmanager describe-secret': {
    const s = state.secrets[flag('--secret-id')];
    out({ CreatedDate: s.created, LastChangedDate: s.changed });
    break;
  }
  case 'secretsmanager get-secret-value':
    out({ SecretString: state.secrets[flag('--secret-id')].value });
    break;
  case 'secretsmanager put-secret-value': {
    const source = flag('--secret-string');
    if (!source.startsWith('file://')) fail('test: secrets must arrive through a file, never as an argument');
    const s = state.secrets[flag('--secret-id')];
    s.value = readFileSync(source.slice('file://'.length), 'utf8');
    s.changed = new Date(Date.now() + 120000).toISOString();
    out({ VersionId: 'v2' });
    break;
  }
  case 'logs filter-log-events': {
    // Like CloudWatch: events from --start-time on, oldest first, at most --max-items of them.
    const since = Number(flag('--start-time') ?? 0), max = Number(flag('--max-items') ?? Infinity);
    out({ events: (state.appLogs ?? []).filter((e) => e.timestamp >= since).sort((a, b) => a.timestamp - b.timestamp).slice(0, max) });
    break;
  }
  case 'ec2 describe-managed-prefix-lists':
    out({ PrefixLists: [{ PrefixListId: 'pl-0123abcd', PrefixListName: 'com.amazonaws.global.cloudfront.origin-facing' }] });
    break;
  case 'autoscaling describe-auto-scaling-groups':
    out({ AutoScalingGroups: [{ Instances: [{ InstanceId: 'i-0abc', LifecycleState: 'InService', HealthStatus: 'Healthy' }] }] });
    break;
  case 'ssm send-command': {
    const line = commandLine().replace(/'/g, '');
    state.lastDocument = flag('--document-name');
    let ok = true, output = 'ok';
    if (line.startsWith('arbor check-migrations')) { ok = !state.pendingMigrations; output = ok ? 'All migrations applied' : 'Pending migration 063_example.sql'; }
    if (line.startsWith('arbor migrate')) { state.pendingMigrations = false; output = '[arbor] Snapshot arbor-pre-migrate-x is available'; }
    state.command = { id: `cmd-${state.calls.length}`, status: ok ? 'Success' : 'Failed', output, polls: 0 };
    out({ Command: { CommandId: state.command.id } });
    break;
  }
  case 'ssm get-command-invocation':
    if (state.command.polls++ === 0) fail('An error occurred (InvocationDoesNotExist) when calling the GetCommandInvocation operation');
    out({ Status: state.command.status, StandardOutputContent: state.command.output, StandardErrorContent: '' });
    break;
  default:
    fail(`fake-aws: unsupported call ${service} ${action}`, 2);
}
