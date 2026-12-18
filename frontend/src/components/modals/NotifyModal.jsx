import { useState } from 'react';

export function NotifyModal({ isOpen, onClose, onSend, message = '' }) {
  const [text, setText] = useState(message);

  if (!isOpen) return null;

  const handleSubmit = (e) => {
    e.preventDefault();
    if (!text.trim()) return;
    onClose();
    onSend(text.trim());
  };

  return (
    <div className="om-dropdown" style={{ width: 290, padding: 12 }}>
      <div className="om-kpi-top" style={{ marginBottom: 8 }}>Notificação na TV</div>
      <form onSubmit={handleSubmit} style={{ display: 'flex', gap: 6 }}>
        <input
          className="om-input"
          value={text}
          onChange={(e) => setText(e.target.value)}
          placeholder="Mensagem na TV..."
          style={{ flex: 1, minWidth: 0 }}
        />
        <button type="submit" className="om-btn primary">Enviar</button>
      </form>
    </div>
  );
}

export default NotifyModal;