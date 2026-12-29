import { useState, useEffect } from 'react';

export function CommandPalette({ isOpen, onClose, tabs, currentTab, onSelectTab, lang, icons }) {
  const [filter, setFilter] = useState('');
  const [activeIndex, setActiveIndex] = useState(0);

  const filtered = tabs.filter((t) =>
    (t.pt + t.en).toLowerCase().includes(filter.toLowerCase())
  );

  useEffect(() => {
    if (isOpen) {
      setFilter('');
      setActiveIndex(0);
    }
  }, [isOpen]);

  useEffect(() => {
    setActiveIndex(0);
  }, [filter]);

  if (!isOpen) return null;

  const clampedIndex = filtered.length > 0 ? Math.min(activeIndex, filtered.length - 1) : 0;

  const handleSelect = (tabId) => {
    onSelectTab(tabId);
    onClose();
  };

  const handleKeyDown = (e) => {
    if (e.key === 'ArrowDown') {
      e.preventDefault();
      if (filtered.length > 0) setActiveIndex((prev) => (prev + 1) % filtered.length);
    } else if (e.key === 'ArrowUp') {
      e.preventDefault();
      if (filtered.length > 0) setActiveIndex((prev) => (prev - 1 + filtered.length) % filtered.length);
    } else if (e.key === 'Enter') {
      e.preventDefault();
      const target = filtered[clampedIndex];
      if (target) handleSelect(target.id);
    }
  };

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div
        className="om-modal"
        role="dialog"
        aria-modal="true"
        aria-label="Paleta de comandos"
        style={{ maxWidth: 420 }}
        onClick={(e) => e.stopPropagation()}
        onKeyDown={handleKeyDown}
      >
        <input
          className="om-input"
          autoFocus
          placeholder="Ir para tela..."
          value={filter}
          onChange={(e) => setFilter(e.target.value)}
          style={{ width: '100%', marginBottom: 10 }}
        />
        {filtered.length === 0 ? (
          <div style={{ fontSize: 13, color: 'var(--muted)', padding: '8px 10px' }}>Nenhuma tela encontrada</div>
        ) : (
          filtered.map((t, idx) => (
            <button
              key={t.id}
              type="button"
              className={`om-nav-item ${idx === clampedIndex ? 'active' : ''}`}
              onMouseEnter={() => setActiveIndex(idx)}
              onClick={() => handleSelect(t.id)}
            >
              <span className="om-nav-left">{icons[t.id]}<span>{lang === 'pt' ? t.pt : t.en}</span></span>
              {t.id === currentTab && <span className="om-pill blue mono">atual</span>}
            </button>
          ))
        )}
      </div>
    </div>
  );
}

export default CommandPalette;
