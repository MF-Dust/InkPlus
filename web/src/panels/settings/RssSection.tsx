import { useRef } from 'preact/hooks';
import { ArrowDown, ArrowUp, Pencil, Trash2, ICON_SIZE } from '../../components/Icons';
import { Button, IconButton } from '../../components/ui/Button';
import { Badge } from '../../components/ui/Feedback';
import { FieldGroup, TextAreaField, TextField } from '../../components/ui/Form';
import type { Messages } from '../../i18n';
import {
  inferFeedName, RSS_MAX_FEEDS, serializeRssFeedList, type RssDraft, type validateRssDraft,
} from '../../utils/rss';

export function RssSection({ t, rss, check, disabled, onChange }: {
  t: Messages; rss: RssDraft; check: ReturnType<typeof validateRssDraft>;
  disabled: boolean; onChange: (n: RssDraft) => void;
}) {
  const s = t.settings;
  const urlRef = useRef<HTMLInputElement>(null);
  const { items, rows, errorLine, error, count } = check;
  const { bulk, edit } = rss;
  const { name, url, index } = edit ?? { name: '', url: '', index: items.length };
  const editing = index < items.length;
  const full = !editing && items.length >= RSS_MAX_FEEDS;
  const busy = disabled || !!edit;
  const message = error && (errorLine ? s.rssErrLine(errorLine) + ' - ' : '') + s[error];
  const set = (next: typeof items) => onChange({ ...rss, feeds: serializeRssFeedList(next), edit: undefined });
  const clear = () => onChange({ ...rss, edit: undefined });
  const submit = () => {
    if (disabled || !edit || error) return;
    set(rows);
    urlRef.current?.focus();
  };
  const move = (i: number, d: number) => {
    const next = [...items];
    next.splice(i + d, 0, next.splice(i, 1)[0]);
    set(next);
  };
  const onKey = (e: KeyboardEvent) => {
    if (e.isComposing) return;
    if (e.key === 'Enter') {
      e.preventDefault();
      submit();
    } else if (e.key === 'Escape') clear();
  };

  return (
    <div class="form-grid">
      <FieldGroup title={s.rss} description={s.rssHint} />
      <TextField
        label={s.rssRelay}
        value={rss.relay}
        placeholder="http://..."
        hint={s.rssRelayHint}
        error={check.relayInvalid ? s.rssErrRelay : undefined}
        disabled={disabled}
        onInput={(relay) => onChange({ ...rss, relay })}
      />
      <TextField
        label={s.rssKey}
        type="password"
        autoComplete="new-password"
        value={rss.key ?? ''}
        hint={s.rssKeyHint}
        error={check.keyInvalid ? s.rssErrKey : undefined}
        disabled={disabled}
        onInput={(key) => onChange({ ...rss, key })}
      />
      <div class="field field--full">
        <div class="files-row">
          <span class="field-label">
            {s.rssFeeds} <Badge tone={count > RSS_MAX_FEEDS ? 'danger' : 'gray'}>{count}/{RSS_MAX_FEEDS}</Badge>
          </span>
          <Button
            size="sm"
            variant="ghost"
            disabled={busy || (bulk && !!errorLine)}
            onClick={() => onChange({ ...rss, bulk: !bulk })}
          >
            {bulk ? s.rssListMode : s.rssBulkMode}
          </Button>
        </div>
        {bulk ? (
          <TextAreaField
            full
            label={s.rssExample}
            value={rss.feeds}
            rows={6}
            error={message}
            disabled={disabled}
            onInput={(feeds) => onChange({ ...rss, feeds })}
          />
        ) : (
          <>
            {!full && (
              <div class="rss-add">
                <input
                  class="input"
                  aria-label={s.rssNamePh}
                  placeholder={url ? inferFeedName(url) : s.rssNamePh}
                  value={name}
                  disabled={disabled}
                  onKeyDown={onKey}
                  onInput={(e) => onChange({ ...rss, edit: { index, name: e.currentTarget.value, url } })}
                />
                <input
                  ref={urlRef}
                  class="input"
                  aria-label={s.rssUrlPh}
                  placeholder={s.rssUrlPh}
                  inputMode="url"
                  value={url}
                  disabled={disabled}
                  onKeyDown={onKey}
                  onInput={(e) => {
                    const value = e.currentTarget.value;
                    const p = value.indexOf('|');
                    onChange({ ...rss, edit: {
                      index, name: p > 0 ? value.slice(0, p).trim() : name,
                      url: p > 0 ? value.slice(p + 1).trim() : value,
                    } });
                  }}
                />
                <Button disabled={disabled || !edit || !!error} onClick={submit}>
                  {editing ? s.rssUpdateBtn : s.rssAddBtn}
                </Button>
                {edit && <Button variant="ghost" disabled={disabled} onClick={clear}>{t.common.cancel}</Button>}
              </div>
            )}
            {message && <span class="field-error" role="alert">{message}</span>}
            {items.length > 0 && (
              <div class="card rss-list">
                {items.map((it, i) => (
                  <div class={`wifi-row${index === i ? ' is-editing' : ''}`} key={i}>
                    <span class="row-body">
                      <span class="row-title">{i + 1}. {it.name}</span>
                      <span class="row-meta mono" title={it.url}>{it.url}</span>
                    </span>
                    <span class="wifi-actions">
                      <IconButton label={s.rssUp} disabled={busy || i === 0} onClick={() => move(i, -1)}>
                        <ArrowUp size={ICON_SIZE.sm} />
                      </IconButton>
                      <IconButton label={s.rssDown} disabled={busy || i === items.length - 1} onClick={() => move(i, 1)}>
                        <ArrowDown size={ICON_SIZE.sm} />
                      </IconButton>
                      <IconButton label={s.rssEdit} disabled={busy} onClick={() => {
                        onChange({ ...rss, edit: { ...it, index: i } });
                        requestAnimationFrame(() => urlRef.current?.focus());
                      }}>
                        <Pencil size={ICON_SIZE.sm} />
                      </IconButton>
                      <IconButton label={t.files.actPurge} danger disabled={busy} onClick={() => set(items.filter((_, k) => k !== i))}>
                        <Trash2 size={ICON_SIZE.sm} />
                      </IconButton>
                    </span>
                  </div>
                ))}
              </div>
            )}
          </>
        )}
      </div>
    </div>
  );
}
