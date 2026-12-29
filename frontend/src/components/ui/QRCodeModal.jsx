import { useEffect, useState } from 'react';

export function QRCodeModal({ isOpen, onClose, url }) {
  const [svg, setSvg] = useState('');
  const [error, setError] = useState('');

  useEffect(() => {
    let active = true;
    if (isOpen && url) {
      setError('');
      setSvg('');
      import('qrcode')
        .then((QRCode) => QRCode.toString(url, { type: 'svg', margin: 1, width: 220 }))
        .then((result) => {
          if (active) setSvg(result);
        })
        .catch(() => {
          if (active) setError('Não foi possível gerar o QR Code.');
        });
    }
    return () => {
      active = false;
    };
  }, [isOpen, url]);

  if (!isOpen) return null;

  return (
    <div className="om-modal-bg" onClick={onClose}>
      <div
        className="om-modal"
        role="dialog"
        aria-modal="true"
        aria-label="Abrir no Celular"
        style={{ maxWidth: 320, textAlign: 'center' }}
        onClick={(e) => e.stopPropagation()}
      >
        <div className="om-card-head" style={{ marginBottom: 10 }}>
          <span className="om-card-label" style={{ color: 'var(--text)' }}>Abrir no Celular</span>
        </div>
        {error ? (
          <div style={{ fontSize: 12.5, color: 'var(--err)', marginBottom: 12 }}>{error}</div>
        ) : svg ? (
          <div
            style={{ background: '#fff', padding: 12, borderRadius: 10, display: 'inline-block', marginBottom: 10 }}
            dangerouslySetInnerHTML={{ __html: svg }}
          />
        ) : (
          <div style={{ fontSize: 12.5, color: 'var(--muted)', marginBottom: 12 }}>Gerando QR Code...</div>
        )}
        <div className="mono" style={{ fontSize: 12, color: 'var(--muted)', marginBottom: 12 }}>
          {url}
        </div>
        <button className="om-btn" onClick={onClose}>Fechar</button>
      </div>
    </div>
  );
}

export default QRCodeModal;
