export function ProcessesTab({ status }) {
  return (
    <div className="om-card">
      <div className="om-card-head">
        <span className="om-card-label">Processos em Execução (Top RAM)</span>
        {status?.memory && (
          <span className="om-pill blue mono">
            RAM Processos: {status.memory.used_mb.toFixed(0)} / {status.memory.total_mb} MiB ({status.memory.used_pct.toFixed(1)}%)
          </span>
        )}
      </div>
      {status?.memory && (
        <div className="om-bar" style={{ marginBottom: 14 }}>
          <div className="om-bar-fill" style={{ width: `${Math.min(100, status.memory.used_pct)}%` }} />
        </div>
      )}
      <div className="om-table-wrap">
        <table className="om-table">
          <thead><tr><th>PID</th><th>Nome</th><th>TitleID</th><th>RAM</th></tr></thead>
          <tbody>
            {(status?.processes || []).map((p) => (
              <tr key={p.pid}><td className="mono">{p.pid}</td><td className="mono">{p.name}</td><td className="mono">{p.title_id}</td><td className="mono">{p.mem_mb.toFixed(1)} MiB</td></tr>
            ))}
          </tbody>
        </table>
      </div>
    </div>
  );
}

export default ProcessesTab;
