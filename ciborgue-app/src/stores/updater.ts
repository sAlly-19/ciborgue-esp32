import AsyncStorage from '@react-native-async-storage/async-storage';
import Constants from 'expo-constants';
import type { File } from 'expo-file-system';
import { useSyncExternalStore } from 'react';
import {
  checkForUpdate,
  downloadAndVerifyApk,
  launchAndroidInstaller,
  UpdaterError,
  type ReleaseInfo,
} from '../api/updater';

const AUTO_CHECK_KEY = 'ciborgue.autoUpdate';
const LAST_CHECK_KEY = 'ciborgue.lastUpdateCheck';
const AUTO_CHECK_INTERVAL_MS = 6 * 60 * 60 * 1000;

export type UpdateStatus =
  | 'idle'
  | 'checking'
  | 'up-to-date'
  | 'available'
  | 'downloading'
  | 'verifying'
  | 'ready'
  | 'error';

export interface UpdaterState {
  status: UpdateStatus;
  currentVersion: string;
  latest: ReleaseInfo | null;
  progress: number;
  message: string;
  error: string;
  lastCheckedAt: number | null;
  autoCheck: boolean;
}

function getAppVersion(): string {
  return Constants.expoConfig?.version ?? '1.0.0';
}

let state: UpdaterState = {
  status: 'idle',
  currentVersion: getAppVersion(),
  latest: null,
  progress: 0,
  message: '',
  error: '',
  lastCheckedAt: null,
  autoCheck: true,
};

let verifiedFile: File | null = null;
let initialized = false;
const listeners = new Set<() => void>();

function publish() {
  listeners.forEach(listener => listener());
}

function setState(patch: Partial<UpdaterState>) {
  state = { ...state, ...patch };
  publish();
}

export function useUpdater(): UpdaterState {
  return useSyncExternalStore(
    listener => {
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
    () => state,
    () => state,
  );
}

export function initUpdater(): () => void {
  if (initialized) return () => {};
  initialized = true;
  let active = true;

  void Promise.all([
    AsyncStorage.getItem(AUTO_CHECK_KEY).catch(() => null),
    AsyncStorage.getItem(LAST_CHECK_KEY).catch(() => null),
  ]).then(([savedAuto, savedTime]) => {
    if (!active) return;
    const autoCheck = savedAuto === null ? true : savedAuto === 'true';
    const lastCheckedAt = savedTime ? Number(savedTime) || null : null;
    setState({ autoCheck, lastCheckedAt, currentVersion: getAppVersion() });

    const elapsed = lastCheckedAt ? Date.now() - lastCheckedAt : Infinity;
    if (autoCheck && elapsed >= AUTO_CHECK_INTERVAL_MS) {
      void checkNow({ silent: true });
    }
  });

  return () => {
    active = false;
  };
}

export async function setAutoCheck(enabled: boolean): Promise<void> {
  setState({ autoCheck: enabled });
  await AsyncStorage.setItem(AUTO_CHECK_KEY, String(enabled));
}

export async function checkNow({ silent = false }: { silent?: boolean } = {}): Promise<void> {
  if (state.status === 'checking' || state.status === 'downloading' || state.status === 'verifying') return;
  const currentVersion = getAppVersion();
  if (!silent) {
    setState({ status: 'checking', error: '', message: '', currentVersion });
  }

  try {
    const result = await checkForUpdate(currentVersion);
    const now = Date.now();
    void AsyncStorage.setItem(LAST_CHECK_KEY, String(now)).catch(() => {});

    if (result.latest && result.updateAvailable) {
      verifiedFile = null;
      setState({
        status: 'available',
        latest: result.latest,
        lastCheckedAt: now,
        error: '',
        message: `Nova versão v${result.latest.version} disponível.`,
      });
    } else {
      setState({
        status: 'up-to-date',
        latest: result.latest,
        lastCheckedAt: now,
        error: '',
        message: result.message ?? `Você já está na versão mais recente (v${currentVersion}).`,
      });
    }
  } catch (error) {
    if (silent) return;
    const msg = error instanceof UpdaterError ? error.message : 'Não foi possível verificar atualizações.';
    setState({ status: 'error', error: msg, message: '' });
  }
}

export async function startApkUpdate(): Promise<void> {
  const latest = state.latest;
  if (!latest?.apk) {
    setState({ status: 'error', error: 'Nenhum pacote APK encontrado nesta release.' });
    return;
  }
  if (state.status === 'downloading' || state.status === 'verifying') return;

  try {
    if (verifiedFile && verifiedFile.exists) {
      await launchAndroidInstaller(verifiedFile);
      return;
    }

    setState({ status: 'downloading', progress: 0, error: '', message: 'Baixando atualização…' });
    const file = await downloadAndVerifyApk(
      latest.apk,
      progress => setState({ progress }),
      phase => setState({ status: phase, message: phase === 'verifying' ? 'Validando integridade SHA-256…' : 'Baixando atualização…' }),
    );
    verifiedFile = file;
    setState({
      status: 'ready',
      progress: 1,
      error: '',
      message: `SHA-256 confirmado. Abrindo instalador da versão v${latest.version}…`,
    });
    await launchAndroidInstaller(file);
  } catch (error) {
    verifiedFile = null;
    const msg = error instanceof UpdaterError ? error.message : 'Falha ao baixar ou iniciar a instalação.';
    setState({ status: 'error', progress: 0, error: msg, message: '' });
  }
}
