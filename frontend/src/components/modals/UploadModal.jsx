export function UploadModal({ isOpen, onClose, fileName, progress, speed, onCancel }) {
  if (!isOpen) return null;

  return (
    <div className="om-card" style={{ borderColor: 'var(--blue)' }}>
      <div className="om-card-head" style={{ marginBottom: 8 }}>
        <span className="om-card-label" style={{ color: 'var(--text)' }}>Enviando: {fileName}</span>
        <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
          <span className="om-pill blue mono">{progress}% • {speed.toFixed(1)} MB/s</span>
          <button className="om-btn danger" onClick={onCancel}>Cancelar</button>
        </div>
      </div>
      <div className="om-bar">
        <div className="om-bar-fill" style={{ width: `${progress}%` }} />
      </div>
    </div>
  );
}

export default UploadModal;