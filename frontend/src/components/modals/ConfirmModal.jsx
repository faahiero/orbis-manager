import { useState, useEffect } from 'react';

export function ConfirmModal({ isOpen, onClose, title, message, onConfirm, confirmLabel = 'Confirmar', danger = false }) {
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (!isOpen) setBusy(false);
  }, [isOpen]);

  if (!isOpen) return null;

  const handleConfirm = async () => {
    if (busy || !onConfirm) return;
    setBusy(true);
    try {
      const ok = await onConfirm();
      if (ok !== false) onClose();
    } finally {
      setBusy(false);
    }
  };

  return (
    <div className="om-modal-bg" onClick={() => { if (!busy) onClose(); }}>
      <div
        className="om-modal"
        role="dialog"
        aria-modal="true"
        aria-label={title || 'Confirmação'}
        style={{ maxWidth: 420 }}
        onClick={(e) => e.stopPropagation()}
      >
        <div className="om-card-head" style={{ marginBottom: 10 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>{title}</span>
        </div>
        <div style={{ fontSize: 13, color: 'var(--muted)', marginBottom: 16 }}>{message}</div>
        <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
          <button type="button" className="om-btn" disabled={busy} onClick={onClose}>Cancelar</button>
          <button type="button" className={`om-btn ${danger ? 'danger' : 'primary'}`} disabled={busy} onClick={handleConfirm}>
            {busy ? 'Aguarde...' : confirmLabel}
          </button>
        </div>
      </div>
    </div>
  );
}

export default ConfirmModal;
