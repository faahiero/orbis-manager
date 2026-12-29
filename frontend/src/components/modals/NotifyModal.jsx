import { useState, useEffect } from 'react';

export function NotifyModal({ isOpen, onClose, onSend }) {
  const [text, setText] = useState('');
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (!isOpen) {
      setBusy(false);
    }
  }, [isOpen]);

  if (!isOpen) return null;

  const handleSubmit = async (e) => {
    e.preventDefault();
    const msg = text.trim();
    if (!msg || busy) return;
    setBusy(true);
    try {
      const ok = await onSend(msg);
      if (ok !== false) {
        setText('');
        onClose();
      }
    } finally {
      setBusy(false);
    }
  };

  return (
    <div className="om-dropdown" role="dialog" aria-modal="true" aria-label="Notificação na TV" style={{ width: 290, padding: 12 }}>
      <div className="om-kpi-top" style={{ marginBottom: 8 }}>Notificação na TV</div>
      <form onSubmit={handleSubmit} style={{ display: 'flex', gap: 6 }}>
        <input
          className="om-input"
          autoFocus
          disabled={busy}
          value={text}
          onChange={(e) => setText(e.target.value)}
          placeholder="Mensagem na TV..."
          style={{ flex: 1, minWidth: 0 }}
        />
        <button type="submit" className="om-btn primary" disabled={busy}>
          {busy ? '...' : 'Enviar'}
        </button>
      </form>
    </div>
  );
}

export default NotifyModal;
