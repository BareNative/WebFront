// How long the specs wait: one budget for a condition, and a longer one for the spec, so that the condition is what is reported.
// On a Windows machine of the CI, the tests that use files were seen to stop together for up to eight seconds while another one
// built, for a reason not established (#1115): the five seconds Jasmine gives by default end a spec whose page only waits.
import './async-diagnostics.js';

export const conditionMs = webFrontTestAsync.timeoutMs;
export const specMs = webFrontTestAsync.specTimeoutMs;
jasmine.DEFAULT_TIMEOUT_INTERVAL = specMs;
