import { useCallback, useEffect, useRef, useState } from 'preact/hooks';
import type { ConfirmState, ToastMessage, ToastTone } from '../types';

let toastSeq = 0;

/**
 * Owns the transient toast and the single confirmation dialog. A new toast or
 * confirmation replaces any previous one, so stale dialogs cannot linger.
 */
export function useNotifications() {
  const [toast, setToast] = useState<ToastMessage | null>(null);
  const [confirm, setConfirm] = useState<ConfirmState | null>(null);
  const [confirmBusy, setConfirmBusy] = useState(false);
  const timerRef = useRef<number | undefined>(undefined);
  const remainRef = useRef<number>(0);
  const startedAtRef = useRef<number>(0);
  const activeIdRef = useRef<number>(0);

  const clearTimer = useCallback(() => {
    if (timerRef.current !== undefined) {
      window.clearTimeout(timerRef.current);
      timerRef.current = undefined;
    }
  }, []);

  useEffect(() => clearTimer, [clearTimer]);

  const scheduleDismiss = useCallback(
    (id: number, delayMs: number) => {
      clearTimer();
      remainRef.current = delayMs;
      startedAtRef.current = Date.now();
      activeIdRef.current = id;
      timerRef.current = window.setTimeout(() => {
        setToast((current) => (current?.id === id ? null : current));
        timerRef.current = undefined;
        remainRef.current = 0;
      }, delayMs);
    },
    [clearTimer],
  );

  const notify = useCallback(
    (text: string, tone: ToastTone = 'info') => {
      const id = ++toastSeq;
      setToast({ id, text, tone });
      scheduleDismiss(id, tone === 'err' ? 5000 : 3200);
    },
    [scheduleDismiss],
  );

  const pauseToast = useCallback(() => {
    if (timerRef.current === undefined) return;
    remainRef.current = Math.max(800, remainRef.current - (Date.now() - startedAtRef.current));
    clearTimer();
  }, [clearTimer]);

  const resumeToast = useCallback(() => {
    if (timerRef.current !== undefined || remainRef.current <= 0 || !activeIdRef.current) return;
    scheduleDismiss(activeIdRef.current, remainRef.current);
  }, [scheduleDismiss]);

  const dismissToast = useCallback(() => {
    clearTimer();
    remainRef.current = 0;
    setToast(null);
  }, [clearTimer]);

  const ask = useCallback((dialog: ConfirmState) => setConfirm(dialog), []);
  const clearConfirm = useCallback(() => setConfirm(null), []);

  const runConfirm = useCallback(async () => {
    if (!confirm) return;
    const dialog = confirm;
    setConfirmBusy(true);
    try {
      await dialog.onConfirm();
    } finally {
      setConfirmBusy(false);
      setConfirm(null);
    }
  }, [confirm]);

  return {
    toast,
    notify,
    dismissToast,
    pauseToast,
    resumeToast,
    confirm,
    ask,
    clearConfirm,
    confirmBusy,
    runConfirm,
  };
}
