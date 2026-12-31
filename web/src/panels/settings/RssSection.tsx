import { useRef, useState } from 'preact/hooks';
import { ArrowDown, ArrowUp, Pencil, Trash2, ICON_SIZE } from '../../components/Icons';
import { Button, IconButton } from '../../components/ui/Button';
import { Badge } from '../../components/ui/Feedback';
import { FieldGroup, TextAreaField, TextField } from '../../components/ui/Form';
import type { RssSubscriptions } from '../../generated/schema';
import type { Messages } from '../../i18n';
import {
  inferFeedName, isValidFeedName, isValidFeedUrl,
  parseRssFeedList, RSS_MAX_FEEDS, serializeRssFeedList,
} from '../../utils/rss';

export function RssSection({ t, rss, errorLine, invalid, disabled, onChange }: {
  t: Messages; rss: RssSubscriptions; errorLine: number; invalid: boolean;
  disabled: boolean; onChange: (n: RssSubscriptions) => void;
}) {
  const [bulk, setBulk] = useState(false);
  const [name, setName] = useState('');
  const [url, setUrl] = useState('');
  const [editIdx, setEditIdx] = useState<number | null>(null);
  const [err, setErr] = useState('');
  const urlRef = useRef<HTMLInputElement>(null);

  const items = parseRssFeedList(rss.feeds);
  const full = items.length >= RSS_MAX_FEEDS && editIdx === null;
  const msg = err || (invalid ? (errorLine ? t.settings.rssErrLine(errorLine) : t.settings.rssInvalid) : '');
  const set = (next: typeof items) => onChange({ ...rss, feeds: serializeRssFeedList(next) });
  const clear = () => { setName(''); setUrl(''); setEditIdx(null); setErr(''); };

  const submit = () => {
    const p = url.indexOf('|');
    const u = (p > 0 ? url.slice(p + 1) : url).trim();
    const n = name.trim() || (p > 0 ? url.slice(0, p).trim() : '') || inferFeedName(u);
    const lineNo = editIdx !== null ? editIdx + 1 : items.length + 1;
    if (!isValidFeedName(n) || !isValidFeedUrl(u)) return setErr(t.settings.rssErrLine(lineNo));
    if (items.some((x, i) => i !== editIdx && x.url === u)) return setErr(t.settings.rssErrDup);
    const next = [...items];
    if (editIdx !== null && editIdx < next.length) next[editIdx] = { name: n, url: u };
    else next.push({ name: n, url: u });
    set(next);
    clear();
    urlRef.current?.focus();
  };

  const move = (i: number, d: number) => {
    const a = [...items];
    a.splice(i + d, 0, a.splice(i, 1)[0]);
    if (editIdx === i) setEditIdx(i + d);
    else if (editIdx === i + d) setEditIdx(i);
    set(a);
  };

  const remove = (i: number) => {
    if (editIdx === i) clear();
    else if (editIdx !== null && editIdx > i) setEditIdx(editIdx - 1);
    set(items.filter((_, k) => k !== i));
  };

  const startEdit = (i: number) => {
    setEditIdx(i);
    setName(items[i].name);
    setUrl(items[i].url);
    setErr('');
    urlRef.current?.focus();
  };

  const onKey = (e: KeyboardEvent) => {
    if (e.key === 'Enter') {
      e.preventDefault();
      if (!full && url.trim()) submit();
    } else if (e.key === 'Escape' && editIdx !== null) {
      clear();
    }
  };

  const handleUrl = (v: string) => {
    const p = v.indexOf('|');
    if (p > 0) {
      setName(v.slice(0, p).trim());
      setUrl(v.slice(p + 1).trim());
    } else {
      setUrl(v);
    }
    setErr('');
  };

  return (
    <div class="form-grid">
      <FieldGroup title={t.settings.rss} />
      <TextField
        label={t.settings.rssRelay}
        value={rss.relay}
        maxLength={127}
        disabled={disabled}
        onInput={(relay) => onChange({ ...rss, relay })}
      />
      <TextField
        label={t.settings.rssKey}
        type="password"
        autoComplete="new-password"
        value={rss.key ?? ''}
        maxLength={64}
        hint={t.settings.rssKeyHint}
        disabled={disabled}
        onInput={(key) => onChange({ ...rss, key })}
      />
      <div class="field field--full">
        <div class="files-row">
          <span class="field-label">
            {t.settings.rssFeeds}{' '}
            <Badge tone="gray">{items.length}/{RSS_MAX_FEEDS}</Badge>
          </span>
          <Button
            size="sm"
            variant="ghost"
            type="button"
            disabled={disabled}
            onClick={() => { clear(); setBulk(!bulk); }}
          >
            {bulk ? t.settings.rssListMode : t.settings.rssBulkMode}
          </Button>
        </div>
        {bulk ? (
          <TextAreaField
            full
            label=""
            value={rss.feeds}
            rows={4}
            placeholder={t.settings.rssExample}
            hint={t.settings.rssHint}
            error={msg || undefined}
            disabled={disabled}
            onInput={(feeds) => onChange({ ...rss, feeds })}
          />
        ) : (
          <>
            <div class="rss-add">
              <input
                class="input"
                maxLength={32}
                placeholder={t.settings.rssNamePh}
                value={name}
                disabled={disabled || full}
                onKeyDown={onKey}
                onInput={(e) => { setName(e.currentTarget.value); setErr(''); }}
              />
              <input
                ref={urlRef}
                class="input"
                maxLength={240}
                placeholder={t.settings.rssUrlPh}
                value={url}
                disabled={disabled || full}
                onKeyDown={onKey}
                onInput={(e) => handleUrl(e.currentTarget.value)}
              />
              <Button
                variant="secondary"
                type="button"
                disabled={disabled || full || !url.trim()}
                onClick={submit}
              >
                {editIdx !== null ? t.settings.rssUpdateBtn : t.settings.rssAddBtn}
              </Button>
              {editIdx !== null && (
                <Button variant="ghost" type="button" onClick={clear}>
                  {t.common.cancel}
                </Button>
              )}
            </div>
            <span class={msg ? 'field-error' : 'field-hint'}>
              {msg || t.settings.rssHint}
            </span>
            {items.length > 0 && (
              <div class="card wifi-card">
                <div class="rows">
                  {items.map((it, i) => (
                    <div class={`wifi-row${editIdx === i ? ' is-editing' : ''}`} key={i}>
                      <span class="row-body">
                        <span class="row-title">{i + 1}. {it.name}</span>
                        <span class="row-meta mono">{it.url}</span>
                      </span>
                      <span class="wifi-actions">
                        <IconButton label="Up" disabled={disabled || i === 0} onClick={() => move(i, -1)}>
                          <ArrowUp size={ICON_SIZE.sm} />
                        </IconButton>
                        <IconButton label="Down" disabled={disabled || i === items.length - 1} onClick={() => move(i, 1)}>
                          <ArrowDown size={ICON_SIZE.sm} />
                        </IconButton>
                        <IconButton label="Edit" disabled={disabled} onClick={() => startEdit(i)}>
                          <Pencil size={ICON_SIZE.sm} />
                        </IconButton>
                        <IconButton label={t.files.actPurge} danger disabled={disabled} onClick={() => remove(i)}>
                          <Trash2 size={ICON_SIZE.sm} />
                        </IconButton>
                      </span>
                    </div>
                  ))}
                </div>
              </div>
            )}
          </>
        )}
      </div>
    </div>
  );
}
