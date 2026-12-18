import { useState, useEffect } from 'react';

export function CommandPalette({ isOpen, onClose, tabs, currentTab, onSelectTab, lang, icons }) {
  const [filter, setFilter] = useState('');

  useEffect(() => {
    setFilter('');
  }, [isOpen]);

  if (!isOpen) return null;

  const filtered = tabs.filter((t) =>
    (t.pt + t.en).toLowerCase().includes(filter.toLowerCase())
  );

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div className="om-modal" style={{ maxWidth: 420 }} onClick={(e) => e.stopPropagation()}>
        <input
          className="om-input"
          autoFocus
          placeholder="Ir para tela..."
          value={filter}
          onChange={(e) => setFilter(e.target.value)}
          style={{ width: '100%', marginBottom: 10 }}
        />
        {filtered.map((t) => (
          <button
            key={t.id}
            className="om-nav-item"
            onClick={() => { onSelectTab(t.id); onClose(); }}
          >
            <span className="om-nav-left">{icons[t.id]}<span>{lang === 'pt' ? t.pt : t.en}</span></span>
            {t.id === currentTab && <span className="om-pill blue mono">atual</span>}
          </button>
        ))}
      </div>
    </div>
  );
}

export default CommandPalette;