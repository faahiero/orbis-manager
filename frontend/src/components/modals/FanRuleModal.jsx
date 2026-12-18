import { useState } from 'react';

export function FanRuleModal({ isOpen, onClose, onSave, initialTid = '', initialMode = 'cool' }) {
  const [tid, setTid] = useState(initialTid);
  const [mode, setMode] = useState(initialMode);

  if (!isOpen) return null;

  const handleSubmit = (e) => {
    e.preventDefault();
    if (!tid.trim()) return;
    onClose();
    onSave(tid.trim().toUpperCase(), mode);
  };

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div className="om-modal" style={{ maxWidth: 460 }} onClick={(e) => e.stopPropagation()}>
        <div className="om-card-head" style={{ marginBottom: 10 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>Regra de Fan por Jogo</span>
        </div>
        <form onSubmit={handleSubmit}>
          <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', marginBottom: 14 }}>
            <input
              className="om-input mono"
              autoFocus
              placeholder="TitleID (ex: CUSA00001)"
              value={tid}
              onChange={(e) => setTid(e.target.value)}
              style={{ flex: 1, minWidth: 140 }}
            />
            <select className="om-input" value={mode} onChange={(e) => setMode(e.target.value)}>
              <option value="cool">Frio (62°C)</option>
              <option value="balanced">Balanceado (70°C)</option>
              <option value="silent">Silencioso (76°C)</option>
              <option value="stock">Padrão Sony (79°C)</option>
            </select>
          </div>
          <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
            <button type="button" className="om-btn" onClick={onClose}>Cancelar</button>
            <button type="submit" className="om-btn primary">Salvar Regra</button>
          </div>
        </form>
      </div>
    </div>
  );
}

export default FanRuleModal;