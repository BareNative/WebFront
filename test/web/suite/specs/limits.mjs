// How long the specs wait: one budget for a condition, and a longer one for the spec, so that the condition is what is reported.
// A machine of the CI may answer nothing that touches its disk for eight seconds while another test builds (#1115): the five
// seconds Jasmine gives by default end a spec whose page only waits.
import './async-diagnostics.js';

export const conditionMs = webFrontTestAsync.timeoutMs;
export const specMs = webFrontTestAsync.specTimeoutMs;
jasmine.DEFAULT_TIMEOUT_INTERVAL = specMs;
