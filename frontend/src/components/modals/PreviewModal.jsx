import { useState, useEffect } from 'react';

export function PreviewModal({ isOpen, onClose, preview, onSave }) {
  const [edited, setEdited] = useState('');
  const [saving, setSaving] = useState(false);

  useEffect(() => {
    setEdited(preview?.text || '');
    setSaving(false);
  }, [preview]);

  if (!isOpen || !preview) return null;

  const handleSave = async () => {
    if (saving) return;
    setSaving(true);
    try {
      const ok = await onSave(preview.path, edited);
      if (ok !== false) onClose();
    } finally {
      setSaving(false);
    }
  };

  return (
    <div className="om-modal-bg" onClick={() => { if (!saving) onClose(); }}>
      <div
        className="om-modal"
        role="dialog"
        aria-modal="true"
        aria-label={preview.name || 'Preview'}
        onClick={(e) => e.stopPropagation()}
      >
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 12, gap: 8 }}>
          <strong className="mono" style={{ overflowWrap: 'anywhere' }}>{preview.name}</strong>
          <button type="button" className="om-btn" disabled={saving} onClick={onClose}>Fechar</button>
        </div>
        {preview.type === 'image' ? (
          <img src={preview.url} alt={preview.name} style={{ maxWidth: '100%', borderRadius: 8 }} />
        ) : preview.type === 'video' ? (
          <video src={preview.url} controls autoPlay style={{ width: '100%', maxHeight: '70vh', borderRadius: 8, background: '#000' }} />
        ) : (
          <div>
            <textarea
              className="om-input mono"
              value={edited}
              disabled={saving}
              onChange={(e) => setEdited(e.target.value)}
              style={{ width: '100%', minHeight: 320, fontSize: 12, marginBottom: 10 }}
            />
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
              <button type="button" className="om-btn primary" disabled={saving} onClick={handleSave}>
                {saving ? 'Salvando...' : 'Salvar Alterações'}
              </button>
            </div>
          </div>
        )}
      </div>
    </div>
  );
}

export default PreviewModal;
