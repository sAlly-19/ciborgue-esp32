import * as Crypto from 'expo-crypto';
import { File, Paths } from 'expo-file-system';
import * as IntentLauncher from 'expo-intent-launcher';
import { Platform } from 'react-native';

export const UPDATE_REPO = 'sAlly-19/ciborgue-esp32';
export const LATEST_RELEASE_URL = `https://api.github.com/repos/${UPDATE_REPO}/releases/latest`;
export const ALLOWED_RELEASE_HOSTS = new Set([
  'api.github.com',
  'github.com',
  'objects.githubusercontent.com',
  'release-assets.githubusercontent.com',
]);

export interface ReleaseAsset {
  name: string;
  downloadUrl: string;
  size: number;
  sha256: string | null;
}

export interface ReleaseInfo {
  version: string;
  tagName: string;
  title: string;
  notes: string;
  htmlUrl: string;
  publishedAt: string;
  apk: ReleaseAsset | null;
  checksumAssetUrl: string | null;
}

export interface UpdateCheckResult {
  currentVersion: string;
  latest: ReleaseInfo | null;
  updateAvailable: boolean;
  message?: string;
}

export class UpdaterError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'UpdaterError';
  }
}

export function parseSemver(raw: string): { major: number; minor: number; patch: number; prerelease: boolean } | null {
  const cleaned = raw.trim().replace(/^v/i, '');
  const match = /^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?(?:\+[0-9A-Za-z.-]+)?$/.exec(cleaned);
  if (!match) return null;
  return {
    major: Number(match[1]),
    minor: Number(match[2]),
    patch: Number(match[3]),
    prerelease: Boolean(match[4]),
  };
}

export function compareSemver(a: string, b: string): number {
  const pa = parseSemver(a);
  const pb = parseSemver(b);
  if (!pa || !pb) return 0;
  if (pa.major !== pb.major) return pa.major > pb.major ? 1 : -1;
  if (pa.minor !== pb.minor) return pa.minor > pb.minor ? 1 : -1;
  if (pa.patch !== pb.patch) return pa.patch > pb.patch ? 1 : -1;
  if (pa.prerelease !== pb.prerelease) return pa.prerelease ? -1 : 1;
  return 0;
}

export function assertTrustedReleaseUrl(rawUrl: string): string {
  let parsed: URL;
  try {
    parsed = new URL(rawUrl);
  } catch {
    throw new UpdaterError('URL de atualização inválida.');
  }
  if (parsed.protocol !== 'https:' || !ALLOWED_RELEASE_HOSTS.has(parsed.hostname.toLowerCase())) {
    throw new UpdaterError('Origem de atualização não confiável.');
  }
  return parsed.toString();
}

export function extractSha256FromText(text: string, fileName?: string): string | null {
  if (!text) return null;
  if (fileName) {
    const escaped = fileName.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    const namedMatch = new RegExp(`\\b([0-9a-fA-F]{64})\\s+\\*?${escaped}\\b`).exec(text);
    if (namedMatch) return namedMatch[1].toLowerCase();
  }
  const labeledMatch = /(?:sha-?256)\s*[:=]\s*([0-9a-fA-F]{64})\b/i.exec(text);
  if (labeledMatch) return labeledMatch[1].toLowerCase();

  const bareMatch = /^\s*([0-9a-fA-F]{64})(?:\s+\S+)?\s*$/m.exec(text);
  return bareMatch ? bareMatch[1].toLowerCase() : null;
}

function normalizeDigest(digest: unknown): string | null {
  if (typeof digest !== 'string') return null;
  const match = /^sha256:([0-9a-fA-F]{64})$/i.exec(digest.trim());
  return match ? match[1].toLowerCase() : null;
}

export function parseGitHubRelease(payload: unknown): ReleaseInfo {
  if (!payload || typeof payload !== 'object') {
    throw new UpdaterError('Resposta da release do GitHub inválida.');
  }
  const data = payload as Record<string, unknown>;
  const tagName = typeof data.tag_name === 'string' ? data.tag_name.trim() : '';
  const parsed = parseSemver(tagName);
  const version = parsed ? `${parsed.major}.${parsed.minor}.${parsed.patch}${parsed.prerelease ? '-pre' : ''}` : tagName.replace(/^v/i, '');
  if (!version) throw new UpdaterError('Release sem versão válida.');

  const htmlUrl =
    typeof data.html_url === 'string' && data.html_url
      ? assertTrustedReleaseUrl(data.html_url)
      : `https://github.com/${UPDATE_REPO}/releases`;
  const title = typeof data.name === 'string' && data.name.trim() ? data.name.trim() : `v${version}`;
  const notes = typeof data.body === 'string' ? data.body.trim() : '';
  const publishedAt = typeof data.published_at === 'string' ? data.published_at : '';

  const rawAssets = Array.isArray(data.assets) ? data.assets : [];
  let apk: ReleaseAsset | null = null;
  let checksumAssetUrl: string | null = null;

  for (const item of rawAssets) {
    if (!item || typeof item !== 'object') continue;
    const asset = item as Record<string, unknown>;
    const name = typeof asset.name === 'string' ? asset.name : '';
    const rawDownloadUrl = typeof asset.browser_download_url === 'string' ? asset.browser_download_url : '';
    if (!name || !rawDownloadUrl) continue;

    if (/\.apk$/i.test(name) && !apk) {
      const downloadUrl = assertTrustedReleaseUrl(rawDownloadUrl);
      const size = typeof asset.size === 'number' ? asset.size : 0;
      const sha256 = normalizeDigest(asset.digest) ?? extractSha256FromText(notes, name);
      apk = { name, downloadUrl, size, sha256 };
    } else if (/(?:\.sha256|sha256sums(?:\.txt)?)$/i.test(name) && !checksumAssetUrl) {
      checksumAssetUrl = assertTrustedReleaseUrl(rawDownloadUrl);
    }
  }

  return { version, tagName, title, notes, htmlUrl, publishedAt, apk, checksumAssetUrl };
}

export async function checkForUpdate(
  currentVersion: string,
  fetchImpl: typeof fetch = fetch,
): Promise<UpdateCheckResult> {
  const controller = new AbortController();
  const timeoutId = setTimeout(() => controller.abort(), 10000);

  try {
    const response = await fetchImpl(LATEST_RELEASE_URL, {
      headers: { Accept: 'application/vnd.github+json' },
      signal: controller.signal,
    });

    if (response.status === 404) {
      return {
        currentVersion,
        latest: null,
        updateAvailable: false,
        message: 'Nenhuma release publicada no GitHub até o momento.',
      };
    }

    if (!response.ok) {
      throw new UpdaterError(`Falha ao consultar atualizações (HTTP ${response.status}).`);
    }

    const latest = parseGitHubRelease(await response.json());

    if (latest.apk && !latest.apk.sha256 && latest.checksumAssetUrl) {
      try {
        const checksumResp = await fetchImpl(assertTrustedReleaseUrl(latest.checksumAssetUrl), {
          signal: controller.signal,
        });
        if (checksumResp.ok) {
          const checksumText = await checksumResp.text();
          latest.apk.sha256 = extractSha256FromText(checksumText, latest.apk.name);
        }
      } catch {
        // Keep apk.sha256 null if auxiliary checksum fetch fails
      }
    }

    const updateAvailable = compareSemver(latest.version, currentVersion) > 0;
    return { currentVersion, latest, updateAvailable };
  } catch (error) {
    if (error instanceof UpdaterError) throw error;
    if (error instanceof Error && error.name === 'AbortError') {
      throw new UpdaterError('Tempo esgotado ao consultar o GitHub.');
    }
    throw new UpdaterError('Sem conexão com a internet para verificar atualizações.');
  } finally {
    clearTimeout(timeoutId);
  }
}

function bufferToHex(buffer: ArrayBuffer): string {
  return Array.from(new Uint8Array(buffer), byte => byte.toString(16).padStart(2, '0')).join('');
}

export async function downloadAndVerifyApk(
  apk: ReleaseAsset,
  onProgress?: (progress: number) => void,
  onPhaseChange?: (phase: 'downloading' | 'verifying') => void,
): Promise<File> {
  if (Platform.OS !== 'android') {
    throw new UpdaterError('A instalação automática do APK é exclusiva para Android.');
  }

  const downloadUrl = assertTrustedReleaseUrl(apk.downloadUrl);
  if (!apk.sha256) {
    throw new UpdaterError(
      'Esta release não possui checksum SHA-256 publicado. Abra a página oficial no GitHub para validar manualmente.',
    );
  }

  const safeName = apk.name.replace(/[^a-zA-Z0-9._-]/g, '_') || 'ciborgue-update.apk';
  const destination = new File(Paths.cache, safeName);
  if (destination.exists) {
    destination.delete();
  }

  onPhaseChange?.('downloading');
  onProgress?.(0);

  const downloaded = await File.downloadFileAsync(downloadUrl, destination, {
    idempotent: true,
    onProgress: ({ bytesWritten, totalBytes }) => {
      if (totalBytes > 0) {
        onProgress?.(Math.min(1, Math.max(0, bytesWritten / totalBytes)));
      }
    },
  });

  onPhaseChange?.('verifying');
  const bytes = await downloaded.bytes();
  const digestBuffer = await Crypto.digest(Crypto.CryptoDigestAlgorithm.SHA256, bytes);
  const actualHash = bufferToHex(digestBuffer);

  if (actualHash !== apk.sha256.toLowerCase()) {
    if (downloaded.exists) downloaded.delete();
    throw new UpdaterError(
      'Falha na verificação de integridade (SHA-256 divergente). O arquivo baixado foi removido por segurança.',
    );
  }

  onProgress?.(1);
  return downloaded;
}

export async function launchAndroidInstaller(apkFile: File): Promise<void> {
  if (Platform.OS !== 'android') {
    throw new UpdaterError('Instalador nativo disponível apenas no Android.');
  }
  await IntentLauncher.startActivityAsync('android.intent.action.VIEW', {
    data: apkFile.contentUri,
    flags: 1,
    type: 'application/vnd.android.package-archive',
  });
}
