import { ApiError, record, type Body, type Decoder } from './protocol.ts';

let configuredApiToken = '';

export function setApiToken(token: string) {
  configuredApiToken = token.trim();
}

export function getApiToken() {
  return configuredApiToken;
}

export function normalizeHost(input: string) {
  const host = input.trim().toLowerCase().replace(/^http:\/\//, '').replace(/\/$/, '').replace(/:80$/, '');
  const parts = host.split('.');
  const ipv4 = parts.length === 4 && parts.every(part => /^(0|[1-9][0-9]{0,2})$/.test(part) && Number(part) <= 255);
  const mdns = /^(?:[a-z\d](?:[a-z\d-]{0,61}[a-z\d])?\.)+local$/.test(host);
  if (!ipv4 && !mdns) throw new ApiError('Informe um IPv4 ou um endereço .local na porta 80.');
  return `http://${host}`;
}

function errorMessageFromPayload(payload: unknown): string {
  if (!payload || typeof payload !== 'object' || Array.isArray(payload)) return '';
  const data = payload as Record<string, unknown>;
  for (const key of ['error', 'message'] as const) {
    const val = data[key];
    if (typeof val === 'string' && val.trim()) return val.trim();
  }
  return '';
}

export async function request<T>(host: string, path: string, decode: Decoder<T>, body?: Body,
  options: { signal?: AbortSignal; timeout?: number; token?: string } = {}) {
  const controller = new AbortController();
  const cancel = () => controller.abort();
  options.signal?.addEventListener('abort', cancel, { once: true });
  if (options.signal?.aborted) cancel();
  const timeout = setTimeout(cancel, options.timeout ?? 4200);
  const bearerToken = (options.token ?? configuredApiToken).trim();
  const headers: Record<string, string> = {
    'Content-Type': 'application/json',
    Accept: 'application/json',
  };
  if (bearerToken) {
    headers.Authorization = `Bearer ${bearerToken}`;
  }
  try {
    const response = await fetch(`${host}/api/${path}`, {
      method: body ? 'POST' : 'GET',
      headers,
      body: body ? JSON.stringify(body) : undefined,
      redirect: 'error',
      signal: controller.signal,
    });
    if (!response.ok) {
      let reason = '';
      if (response.headers?.get?.('content-type')?.toLowerCase().includes('json')) {
        try {
          reason = errorMessageFromPayload(await response.json());
        } catch {
          reason = '';
        }
      }
      throw new ApiError(reason || `O Ciborgue respondeu com HTTP ${response.status}.`);
    }
    let data: unknown;
    try { data = await response.json(); }
    catch {
      if (controller.signal.aborted) throw new ApiError('O Ciborgue demorou para responder.');
      throw new ApiError('O endereço retornou JSON inválido.');
    }
    if (response.status === 202 && !Array.isArray(data) && path === 'chat') {
      const pending = record(data);
      const jobId = typeof pending.job_id === 'string' ? pending.job_id.trim() : '';
      if (!jobId) {
        throw new ApiError('Resposta 202 sem job_id valido.');
      }
      while (!controller.signal.aborted) {
        await new Promise(resolve => setTimeout(resolve, 250));
        const pollResp = await fetch(`${host}/api/chat/result?id=${encodeURIComponent(jobId)}`, {
          method: 'GET',
          headers,
          redirect: 'error',
          signal: controller.signal,
        });
        if (!pollResp.ok) {
          throw new ApiError(`Falha ao consultar resposta (HTTP ${pollResp.status}).`);
        }
        const pollData = await pollResp.json();
        const rec = record(pollData);
        if (rec.status === 'pending') continue;
        if (rec.status === 'error' || rec.ok === false) {
          throw new ApiError(errorMessageFromPayload(rec) || 'O Ciborgue falhou ao responder.');
        }
        data = pollData;
        break;
      }
      if (controller.signal.aborted) {
        throw new ApiError('O Ciborgue demorou para responder.');
      }
    }
    if (!Array.isArray(data)) {
      const rec = record(data);
      if (rec.ok === false) {
        throw new ApiError(errorMessageFromPayload(rec) || 'O Ciborgue recusou a solicitação.');
      }
    }
    return decode(data);
  } catch (error) {
    if (error instanceof ApiError) throw error;
    if (controller.signal.aborted) throw new ApiError('O Ciborgue demorou para responder.');
    throw new ApiError('Ciborgue inacessível. Confira o Wi-Fi e o endereço.');
  } finally {
    clearTimeout(timeout);
    options.signal?.removeEventListener('abort', cancel);
  }
}
