import { useState, useEffect } from 'react';

export function PromptModal({ isOpen, onClose, title, label, btnLabel = 'Salvar', onSubmit, initialValue = '' }) {
  const [value, setValue] = useState(initialValue);

  useEffect(() => {
    setValue(initialValue);
  }, [isOpen, initialValue]);

  if (!isOpen) return null;

  const handleSubmit = (e) => {
    e.preventDefault();
    const val = value.trim();
    if (!val) return;
    onClose();
    onSubmit(val);
  };

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div className="om-modal" style={{ maxWidth: 460 }} onClick={(e) => e.stopPropagation()}>
        <div className="om-card-head" style={{ marginBottom: 10 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>{title}</span>
        </div>
        <form onSubmit={handleSubmit}>
          <div style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 8 }}>{label}</div>
          <input
            className="om-input mono"
            autoFocus
            value={value}
            onChange={(e) => setValue(e.target.value)}
            style={{ width: '100%', marginBottom: 14 }}
          />
          <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
            <button type="button" className="om-btn" onClick={onClose}>Cancelar</button>
            <button type="submit" className="om-btn primary">{btnLabel}</button>
          </div>
        </form>
      </div>
    </div>
  );
}

export default PromptModal;