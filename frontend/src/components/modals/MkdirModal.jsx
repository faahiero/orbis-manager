import { useState, useEffect } from 'react';

export function MkdirModal({ isOpen, onClose, basePath, onCreate }) {
  const [name, setName] = useState('');

  useEffect(() => {
    setName('');
  }, [isOpen]);

  if (!isOpen) return null;

  const handleSubmit = async (e) => {
    e.preventDefault();
    const n = name.trim();
    if (!n) return;
    onClose();
    await onCreate(n);
  };

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div className="om-modal" style={{ maxWidth: 420 }} onClick={(e) => e.stopPropagation()}>
        <div className="om-card-head" style={{ marginBottom: 12 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>Nova Pasta</span>
        </div>
        <form onSubmit={handleSubmit}>
          <div style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 8 }}>Destino: <strong className="mono">{basePath}</strong></div>
          <input
            className="om-input mono"
            autoFocus
            placeholder="Nome da nova pasta..."
            value={name}
            onChange={(e) => setName(e.target.value)}
            style={{ width: '100%', marginBottom: 14 }}
          />
          <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
            <button type="button" className="om-btn" onClick={onClose}>Cancelar</button>
            <button type="submit" className="om-btn primary">Criar Pasta</button>
          </div>
        </form>
      </div>
    </div>
  );
}

export default MkdirModal;