import { useEffect, useRef, useState } from 'preact/hooks';
import { ApiError, authenticate, MOCK_ENABLED } from '../api';
import { SUPPORTED_LOCALES, type LocaleCode, type Messages } from '../i18n';
import type { ThemeMode } from '../types';
import { BookOpen, Eye, EyeOff, Globe, Lock, Moon, Sun, ICON_SIZE } from './Icons';
import { Button, IconButton } from './ui/Button';

interface PinGateProps {
  t: Messages;
  locale: LocaleCode;
  theme: ThemeMode;
  onToggleLocale: () => void;
  onToggleTheme: () => void;
  onAuthenticated: () => void;
}

export function PinGate({
  t,
  locale,
  theme,
  onToggleLocale,
  onToggleTheme,
  onAuthenticated,
}: PinGateProps) {
  const [pin, setPin] = useState('');
  const [showPin, setShowPin] = useState(false);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [lockSec, setLockSec] = useState(0);
  const inputRef = useRef<HTMLInputElement>(null);

  const nextLocale = SUPPORTED_LOCALES.find((l) => l.code !== locale) ?? SUPPORTED_LOCALES[0];
  const nextThemeLabel = theme === 'dark' ? t.common.switchToLight : t.common.switchToDark;

  useEffect(() => {
    if (!MOCK_ENABLED) return;
    void authenticate('000000').then(onAuthenticated);
  }, [onAuthenticated]);

  const locked = lockSec > 0;
  useEffect(() => {
    if (!locked) return;
    const timer = window.setInterval(() => {
      setLockSec((s) => {
        if (s > 1) return s - 1;
        setError('');
        return 0;
      });
    }, 1000);
    return () => window.clearInterval(timer);
  }, [locked]);

  async function submitPin(rawPin: string) {
    const cleaned = rawPin.replace(/\s+/g, '');
    if (!/^\d{6}$/.test(cleaned)) {
      setError(t.auth.pinInvalid);
      return;
    }
    if (busy || lockSec > 0) return;
    setBusy(true);
    setError('');
    try {
      await authenticate(cleaned);
      onAuthenticated();
    } catch (err) {
      if (err instanceof ApiError) {
        if (err.retryAfterMs && err.retryAfterMs > 0) {
          const sec = Math.max(1, Math.ceil(err.retryAfterMs / 1000));
          setLockSec(sec);
          setError(t.auth.pinLocked(sec));
        } else if (err.status === 401) {
          setError(t.auth.pinWrong);
          window.setTimeout(() => {
            inputRef.current?.focus();
            inputRef.current?.select();
          }, 0);
        } else {
          setError(t.common.connError);
        }
      } else {
        setError(t.common.connError);
      }
    } finally {
      setBusy(false);
    }
  }

  function submit(ev: Event) {
    ev.preventDefault();
    void submitPin(pin);
  }

  return (
    <div class="auth-page">
      <div class="auth-card">
        <div class="bookplate">
          <BookOpen size={54} strokeWidth={1} />
          <strong class="brand-name">{t.common.appTitle}</strong>
          {t.common.appSubtitle}
        </div>
        <form onSubmit={submit}>
          <div class="head-tools">
            <IconButton label={nextThemeLabel} onClick={onToggleTheme}>
              {theme === 'dark' ? <Sun size={ICON_SIZE.md} /> : <Moon size={ICON_SIZE.md} />}
            </IconButton>
            <IconButton label={nextLocale.nativeName} onClick={onToggleLocale}>
              <Globe size={ICON_SIZE.md} />
            </IconButton>
          </div>

          <h1 class="auth-title">{t.auth.pinTitle}</h1>
          <p class="auth-desc">{t.auth.pinDesc}</p>

          <div class="input-row">
            <input
              ref={inputRef}
              class="auth-input"
              type={showPin ? 'text' : 'password'}
              inputMode="numeric"
              autoComplete="one-time-code"
              maxLength={7}
              placeholder="000000"
              aria-label={t.auth.pinPlaceholder}
              value={pin}
              autoFocus
              disabled={busy || lockSec > 0}
              onInput={(e) => {
                const filtered = e.currentTarget.value.replace(/[^\d\s]/g, '');
                setPin(filtered);
                const cleaned = filtered.replace(/\s+/g, '');
                if (cleaned.length === 6 && !busy && lockSec === 0) {
                  void submitPin(cleaned);
                }
              }}
            />
            <IconButton
              label={showPin ? t.settings.hidePassword : t.settings.showPassword}
              onClick={() => setShowPin((v) => !v)}
            >
              {showPin ? <EyeOff size={ICON_SIZE.md} /> : <Eye size={ICON_SIZE.md} />}
            </IconButton>
          </div>

          {error && (
            <p class="auth-error" role="alert">
              {lockSec > 0 ? t.auth.pinLocked(lockSec) : error}
            </p>
          )}

          <div class="auth-actions">
            <Button type="submit" variant="primary" disabled={busy || lockSec > 0}>
              <Lock size={ICON_SIZE.sm} />
              {busy ? t.auth.pinVerifying : t.auth.pinSubmit}
            </Button>
          </div>

          <p class="auth-note">{t.auth.pinNote}</p>
        </form>
      </div>
    </div>
  );
}
