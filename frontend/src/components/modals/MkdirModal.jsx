import { useState, useEffect } from 'react';

export function MkdirModal({ isOpen, onClose, basePath, onCreate }) {
  const [name, setName] = useState('');
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (isOpen) {
      setName('');
      setBusy(false);
    }
  }, [isOpen]);

  if (!isOpen) return null;

  const handleSubmit = async (e) => {
    e.preventDefault();
    const n = name.trim();
    if (!n || busy) return;
    setBusy(true);
    try {
      const ok = await onCreate(n);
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
        aria-label="Nova Pasta"
        style={{ maxWidth: 420 }}
        onClick={(e) => e.stopPropagation()}
      >
        <div className="om-card-head" style={{ marginBottom: 12 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>Nova Pasta</span>
        </div>
        <form onSubmit={handleSubmit}>
          <div style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 8 }}>Destino: <strong className="mono">{basePath}</strong></div>
          <input
            className="om-input mono"
            autoFocus
            disabled={busy}
            placeholder="Nome da nova pasta..."
            value={name}
            onChange={(e) => setName(e.target.value)}
            style={{ width: '100%', marginBottom: 14 }}
          />
          <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
            <button type="button" className="om-btn" disabled={busy} onClick={onClose}>Cancelar</button>
            <button type="submit" className="om-btn primary" disabled={busy}>
              {busy ? 'Criando...' : 'Criar Pasta'}
            </button>
          </div>
        </form>
      </div>
    </div>
  );
}

export default MkdirModal;
