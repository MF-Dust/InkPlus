import type { ComponentChildren } from 'preact';
import { SUPPORTED_LOCALES, type LocaleCode, type Messages } from '../i18n';
import type { NavTab, ThemeMode } from '../types';
import {
  BookOpen,
  Cpu,
  Folder,
  Globe,
  Image,
  Lock,
  Moon,
  Settings2,
  SlidersHorizontal,
  Sun,
  Type,
  ICON_SIZE,
} from './Icons';
import { IconButton } from './ui/Button';

export interface NavItem {
  id: NavTab;
  label: string;
  icon: ComponentChildren;
}

export function buildNavItems(t: Messages): NavItem[] {
  return [
    { id: 'files', label: t.nav.files, icon: <Folder size={ICON_SIZE.md} /> },
    { id: 'fonts', label: t.nav.fonts, icon: <Type size={ICON_SIZE.md} /> },
    { id: 'standby', label: t.nav.standby, icon: <Image size={ICON_SIZE.md} /> },
    { id: 'device', label: t.nav.device, icon: <Cpu size={ICON_SIZE.md} /> },
    { id: 'settings', label: t.nav.settings, icon: <Settings2 size={ICON_SIZE.md} /> },
  ];
}

interface ConsoleHeaderProps {
  activeTab: NavTab;
  onSelect: (tab: NavTab) => void;
  t: Messages;
  locale: LocaleCode;
  theme: ThemeMode;
  board?: string;
  onOpenQuick: () => void;
  onToggleTheme: () => void;
  onToggleLocale: () => void;
  onLock: () => void;
}

export function ConsoleHeader({
  activeTab,
  onSelect,
  t,
  locale,
  theme,
  board,
  onOpenQuick,
  onToggleTheme,
  onToggleLocale,
  onLock,
}: ConsoleHeaderProps) {
  const nextLocale = SUPPORTED_LOCALES.find((item) => item.code !== locale) ?? SUPPORTED_LOCALES[0];
  return (
    <header class="console-head">
      <div class="brand-name" title={board}>
        <BookOpen size={24} />
        {t.common.appTitle}
      </div>
      <nav class="main-nav" aria-label={t.aria.primaryNav}>
        {buildNavItems(t).map((item) => (
          <button
            key={item.id}
            type="button"
            aria-current={activeTab === item.id ? 'page' : undefined}
            onClick={() => onSelect(item.id)}
          >
            {item.icon}
            <span>{item.label}</span>
          </button>
        ))}
      </nav>
      <div class="head-tools">
        <IconButton
          class="quick-actions-button"
          label={t.overview.quickActions}
          onClick={onOpenQuick}
        >
          <SlidersHorizontal size={ICON_SIZE.md} />
        </IconButton>
        <IconButton label={theme === 'dark' ? t.common.switchToLight : t.common.switchToDark} onClick={onToggleTheme}>
          {theme === 'dark' ? <Sun size={ICON_SIZE.md} /> : <Moon size={ICON_SIZE.md} />}
        </IconButton>
        <IconButton label={nextLocale.nativeName} onClick={onToggleLocale}>
          <Globe size={ICON_SIZE.md} />
        </IconButton>
        <IconButton label={t.auth.lockSession} onClick={onLock}>
          <Lock size={ICON_SIZE.md} />
        </IconButton>
      </div>
    </header>
  );
}

export function PageHeader({
  title,
  description,
  busy,
  busyLabel,
}: {
  title: string;
  description?: string;
  busy?: boolean;
  busyLabel?: string;
}) {
  return (
    <header class="page-header">
      <div class="page-heading">
        <h1>{title}</h1>
        {description && <p class="page-desc">{description}</p>}
      </div>
      {busy && <span class="page-busy" role="status">{busyLabel}</span>}
    </header>
  );
}
