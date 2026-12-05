import { afterEach } from 'vitest';
import { configure } from '@testing-library/react';
import { clearStoredSettingsForTests } from './lib/apiCache';

// Stored settings are module state; each test starts as a fresh browser session.
afterEach(() => clearStoredSettingsForTests());

// findBy/waitFor give up after 1 second by default. A busy machine (a full verify run, or an agent
// running other work alongside) can take longer to render, so allow 5; passing waits end as soon as
// the element appears, so this costs nothing when the machine is idle.
configure({ asyncUtilTimeout: 5000 });
