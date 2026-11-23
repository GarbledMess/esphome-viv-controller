// The device's JSON API.

export async function getJson(url) {
  const response = await fetch(url);
  if (!response.ok) throw new Error(`${url}: HTTP ${response.status}`);
  return response.json();
}

/** POSTs form fields; resolves to { ok, data } (data = the JSON reply, or {}). */
export async function postForm(url, fields) {
  const response = await fetch(url, { method: 'POST', body: new URLSearchParams(fields) });
  let data = {};
  try {
    data = await response.json();
  } catch {
    // no body
  }
  return { ok: response.ok, data };
}
