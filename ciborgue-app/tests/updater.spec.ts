import { expect, test, vi } from 'vitest';
import {
  assertTrustedReleaseUrl,
  checkForUpdate,
  compareSemver,
  extractSha256FromText,
  parseGitHubRelease,
  parseSemver,
} from '../src/api/updater';

vi.mock('react-native', () => ({ Platform: { OS: 'android' } }));
vi.mock('expo-file-system', () => ({ File: class {}, Paths: { cache: 'file:///cache' } }));
vi.mock('expo-crypto', () => ({ digest: vi.fn(), CryptoDigestAlgorithm: { SHA256: 'SHA-256' } }));
vi.mock('expo-intent-launcher', () => ({ startActivityAsync: vi.fn() }));

test('parseSemver e compareSemver comparam versões corretamente', () => {
  expect(parseSemver('v1.2.3')).toEqual({ major: 1, minor: 2, patch: 3, prerelease: false });
  expect(compareSemver('1.0.1', '1.0.0')).toBe(1);
  expect(compareSemver('v1.2.0', '1.1.9')).toBe(1);
  expect(compareSemver('1.0.0', '1.0.0')).toBe(0);
  expect(compareSemver('1.0.0-beta.1', '1.0.0')).toBe(-1);
  expect(compareSemver('1.0.0', '2.0.0')).toBe(-1);
});

test('assertTrustedReleaseUrl aceita apenas HTTPS do GitHub oficial', () => {
  expect(assertTrustedReleaseUrl('https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v1.1.0')).toContain('https://github.com/');
  expect(assertTrustedReleaseUrl('https://objects.githubusercontent.com/apk/ciborgue.apk')).toContain('objects.githubusercontent.com');
  expect(() => assertTrustedReleaseUrl('http://github.com/sAlly-19/ciborgue-esp32')).toThrow();
  expect(() => assertTrustedReleaseUrl('https://evil.example.com/ciborgue.apk')).toThrow();
});

test('parseGitHubRelease extrai APK, digest SHA-256 oficial e fallback das notas', () => {
  const hash = 'a'.repeat(64);
  const info = parseGitHubRelease({
    tag_name: 'v1.1.0',
    name: 'Versão 1.1.0',
    html_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v1.1.0',
    body: 'Melhorias de alinhamento.',
    published_at: '2026-12-02T12:00:00Z',
    assets: [
      {
        name: 'ciborgue-v1.1.0.apk',
        browser_download_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/download/v1.1.0/ciborgue-v1.1.0.apk',
        size: 123456,
        digest: `sha256:${hash.toUpperCase()}`,
      },
    ],
  });
  expect(info.version).toBe('1.1.0');
  expect(info.apk?.sha256).toBe(hash);

  const hashB = 'b'.repeat(64);
  const fromBody = parseGitHubRelease({
    tag_name: 'v1.2.0',
    html_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v1.2.0',
    body: `SHA-256: ${hashB}`,
    assets: [
      {
        name: 'app.apk',
        browser_download_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/download/v1.2.0/app.apk',
        size: 100,
      },
    ],
  });
  expect(fromBody.apk?.sha256).toBe(hashB);
  expect(extractSha256FromText(`${hashB}  ciborgue.apk`, 'ciborgue.apk')).toBe(hashB);
});

test('checkForUpdate detecta atualização, trata 404 sem erro e busca arquivo .sha256 auxiliar', async () => {
  const noRelease = await checkForUpdate('1.0.0', async () => new Response('', { status: 404 }));
  expect(noRelease.updateAvailable).toBe(false);
  expect(noRelease.latest).toBeNull();
  expect(noRelease.message).toContain('Nenhuma release');

  const hashC = 'c'.repeat(64);
  const mockFetch: typeof fetch = async input => {
    const url = String(input);
    if (url.endsWith('/releases/latest')) {
      return new Response(
        JSON.stringify({
          tag_name: 'v1.1.0',
          html_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v1.1.0',
          body: 'Notas da release',
          assets: [
            {
              name: 'ciborgue.apk',
              browser_download_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/download/v1.1.0/ciborgue.apk',
              size: 500,
            },
            {
              name: 'ciborgue.apk.sha256',
              browser_download_url: 'https://github.com/sAlly-19/ciborgue-esp32/releases/download/v1.1.0/ciborgue.apk.sha256',
              size: 80,
            },
          ],
        }),
        { status: 200 },
      );
    }
    return new Response(`${hashC}  ciborgue.apk\n`, { status: 200 });
  };

  const result = await checkForUpdate('1.0.0', mockFetch);
  expect(result.updateAvailable).toBe(true);
  expect(result.latest?.apk?.sha256).toBe(hashC);
});
