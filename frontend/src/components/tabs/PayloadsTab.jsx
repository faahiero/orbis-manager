import { fmtSize } from '../../utils/format';

export function PayloadsTab({
  status,
  plugins,
  onRefresh,
  onRunPayload,
  onTogglePlugin,
}) {
  return (
    <>
      <div className="om-card" style={{ marginBottom: 16 }}>
        <div className="om-card-head"><span className="om-card-label">Payloads Locais (/data/payloads → elfldr :9021)</span></div>
        {(status?.payloads || []).length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum .elf ou .bin encontrado</div> : (
          <div className="om-table-wrap">
            <table className="om-table">
              <thead><tr><th>Payload</th><th>Tamanho</th><th>Ação</th></tr></thead>
              <tbody>
                {status.payloads.map((p) => {
                  const isSelf = (p.name || '').toLowerCase() === 'orbismgr.elf';
                  return (
                    <tr key={p.name}>
                      <td className="mono">{p.name}</td><td className="mono">{fmtSize(p.size)}</td>
                      <td>
                        {isSelf ? (
                          <span className="om-pill ok" title="Este é o payload do próprio Orbis Manager já ativo na memória">Em execução</span>
                        ) : (
                          <button type="button" className="om-btn primary" onClick={() => onRunPayload(p.name)}>Executar</button>
                        )}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        )}
      </div>

      <div className="om-card">
        <div className="om-card-head">
          <span className="om-card-label">Plugins GoldHEN (/data/GoldHEN/plugins.ini)</span>
          <button type="button" className="om-btn" onClick={onRefresh}>Atualizar</button>
        </div>
        {plugins.length === 0 ? <div style={{ color: 'var(--muted)' }}>Nenhum plugin .prx encontrado em /data/GoldHEN/plugins</div> : (
          <div className="om-table-wrap">
            <table className="om-table">
              <thead><tr><th>Plugin (.prx)</th><th>Status</th><th>Ação</th></tr></thead>
              <tbody>
                {plugins.map((pl) => (
                  <tr key={pl.name}>
                    <td className="mono">{pl.name}</td>
                    <td><span className={`om-pill ${pl.enabled ? 'ok' : ''}`}>{pl.enabled ? 'Ativo' : 'Inativo'}</span></td>
                    <td>
                      <button
                        type="button"
                        className={`om-btn ${pl.enabled ? 'danger' : 'primary'}`}
                        onClick={() => onTogglePlugin(pl.name, pl.enabled ? 0 : 1)}
                      >
                        {pl.enabled ? 'Desativar' : 'Ativar'}
                      </button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>
    </>
  );
}

export default PayloadsTab;
