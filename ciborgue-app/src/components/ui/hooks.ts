import * as Haptics from 'expo-haptics';
import { useEffect, useRef, useState } from 'react';
import { errorText, useConnectionValue } from '../../stores/robot';
import { useFeedback } from '../feedback-context';

export function useAction() {
  const feedback = useFeedback();
  const [notice, setNotice] = useState('');
  const [failed, setFailed] = useState(false);
  const [pending, setPending] = useState(false);
  const running = useRef(false);
  const timeout = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);

  useEffect(() => () => clearTimeout(timeout.current), []);

  async function run(job: () => Promise<unknown>, success = 'Atualizado no Ciborgue.') {
    if (running.current) return;
    running.current = true;
    setPending(true);
    clearTimeout(timeout.current);
    setNotice('');
    try {
      const result = await job();
      setFailed(false);
      const message = typeof result === 'string' && result ? result : success;
      if (feedback && (typeof result !== 'string' || !result)) feedback.showToast({ message, tone: 'success' });
      else setNotice(message);
      void Haptics.notificationAsync(Haptics.NotificationFeedbackType.Success).catch(() => {});
      timeout.current = setTimeout(() => setNotice(''), 4500);
    } catch (error) {
      setFailed(true);
      setNotice(errorText(error));
      void Haptics.notificationAsync(Haptics.NotificationFeedbackType.Error).catch(() => {});
    } finally {
      running.current = false;
      setPending(false);
    }
  }

  return { notice, failed, pending, run };
}

export function useDisabled() {
  return useConnectionValue(s => s.busy || !s.online);
}
