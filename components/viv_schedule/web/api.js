// The device's JSON API.

/** No answer for this long (ms): the controller isn't there. Without a limit, one that has lost power
 *  or Wi-Fi leaves the request waiting, and the page showing its last readings as if they were live. */
export const PATIENCE = 8000;
const SD_PATIENCE = 60000;  // months of history take a while to read

export async function getJson(url) {
  const patience = url.startsWith('/api/log') ? SD_PATIENCE : PATIENCE;
  const response = await fetch(url, { signal: AbortSignal.timeout(patience) });
  if (!response.ok) throw new Error(`${url}: HTTP ${response.status}`);
  return response.json();
}

/** POSTs form fields; resolves to { ok, data } (data = the JSON reply, or {}; data.error says why not). */
export async function postForm(url, fields) {
  let response;
  try {
    response = await fetch(url, { method: 'POST', body: new URLSearchParams(fields), signal: AbortSignal.timeout(PATIENCE) });
  } catch {
    return { ok: false, data: { error: 'Not saved: no answer from the controller' } };
  }
  let data = {};
  try {
    data = await response.json();
  } catch {
    // no body
  }
  return { ok: response.ok, data };
}
