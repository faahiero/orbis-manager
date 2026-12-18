export function ConfirmModal({ isOpen, onClose, title, message, onConfirm, confirmLabel = 'Confirmar', danger = false }) {
  if (!isOpen) return null;

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div className="om-modal" style={{ maxWidth: 420 }} onClick={(e) => e.stopPropagation()}>
        <div className="om-card-head" style={{ marginBottom: 10 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>{title}</span>
        </div>
        <div style={{ fontSize: 13, color: 'var(--muted)', marginBottom: 16 }}>{message}</div>
        <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8 }}>
          <button className="om-btn" onClick={onClose}>Cancelar</button>
          <button className={`om-btn ${danger ? 'danger' : 'primary'}`} onClick={() => { onClose(); onConfirm(); }}>
            {confirmLabel}
          </button>
        </div>
      </div>
    </div>
  );
}

export default ConfirmModal;