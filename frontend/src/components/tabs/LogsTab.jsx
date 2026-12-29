function fmtLogTime(val) {
  if (val === undefined || val === null || val === '') return '—';
  const n = Number(val);
  const d = Number.isFinite(n) ? new Date(n < 1e12 ? n * 1000 : n) : new Date(val);
  if (Number.isNaN(d.getTime())) return String(val);
  return d.toLocaleTimeString('pt-BR', { hour: '2-digit', minute: '2-digit', second: '2-digit' });
}

export function LogsTab({
  lib,
  klogText,
  onFetchKlog,
}) {
  return (
    <div className="om-grid-eq">
      <div className="om-card">
        <div className="om-card-head"><span className="om-card-label">Logs do Orbis Manager ({lib.logs.length})</span></div>
        <div className="om-table-wrap">
          <table className="om-table">
            <thead><tr><th>Hora</th><th>Nível</th><th>Mensagem</th></tr></thead>
            <tbody>
              {[...lib.logs].reverse().map((l, i) => {
                const ts = l.ts ?? l.time ?? l.timestamp;
                const key = `${ts ?? i}-${l.level}-${l.msg}`;
                return (
                  <tr key={key}>
                    <td className="mono" style={{ whiteSpace: 'nowrap', color: 'var(--muted)', fontSize: 12 }}>
                      {fmtLogTime(ts)}
                    </td>
                    <td><span className="om-pill blue">{l.level}</span></td>
                    <td className="mono">{l.msg}</td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      </div>
      <div className="om-card">
        <div className="om-card-head">
          <span className="om-card-label">Kernel Log (/dev/klog)</span>
          <button type="button" className="om-btn" onClick={onFetchKlog}>Ler klog</button>
        </div>
        <pre className="mono" style={{ whiteSpace: 'pre-wrap', fontSize: 12, background: 'var(--panel-2)', padding: 12, borderRadius: 8, border: '1px solid var(--border)', maxHeight: 360, overflow: 'auto', margin: 0 }}>
          {klogText || 'Clique em "Ler klog" para consultar o buffer do kernel.'}
        </pre>
      </div>
    </div>
  );
}

export default LogsTab;
