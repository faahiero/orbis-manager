import { useState } from 'react';

export function PreviewModal({ isOpen, onClose, preview, onSave }) {
  if (!isOpen || !preview) return null;

  const [edited, setEdited] = useState(preview.text || '');

  const handleSave = async () => {
    await onSave(preview.path, edited);
    onClose();
  };

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div className="om-modal" onClick={(e) => e.stopPropagation()}>
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 12 }}>
          <strong className="mono">{preview.name}</strong>
          <button className="om-btn" onClick={onClose}>Fechar</button>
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
              onChange={(e) => setEdited(e.target.value)}
              style={{ width: '100%', minHeight: 320, fontSize: 12, marginBottom: 10 }}
            />
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
              <button className="om-btn primary" onClick={handleSave}>Salvar Alterações</button>
            </div>
          </div>
        )}
      </div>
    </div>
  );
}

export default PreviewModal;