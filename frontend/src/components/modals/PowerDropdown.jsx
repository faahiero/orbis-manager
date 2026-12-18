export function PowerDropdown({ isOpen, onClose, onReboot, onExit, onBuzzer }) {
  if (!isOpen) return null;

  return (
    <div className="om-dropdown">
      <button className="om-drop-item" onClick={() => { onClose(); onBuzzer(); }}>🔊 Tocar Bip (PS4 Slim)</button>
      <button className="om-drop-item danger" onClick={() => { onClose(); onReboot(); }}>🔄 Reiniciar Console</button>
      <button className="om-drop-item danger" onClick={() => { onClose(); onExit(); }}>⏹ Encerrar Orbis Manager</button>
    </div>
  );
}

export default PowerDropdown;