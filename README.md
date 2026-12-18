<h1 align="center">Orbis Manager</h1>

<p align="center">
  <b>Gerenciador Web All-in-One para PlayStation 4 (OrbisOS)</b><br/>
  <sub>Um único payload ELF • Painel Web completo na porta 7070 • Nenhum app cliente necessário</sub>
</p>

---

O **Orbis Manager** (`OrbisMgr.elf`) é um daemon e painel de gerenciamento via navegador para consoles **PlayStation 4** desbloqueados (otimizado e testado com foco no **PS4 Slim**), inspirado na arquitetura e experiência visual do [Prospero Manager](https://github.com/notmaj0r/ProsperoMgr) de PS5.

Basta enviar o `OrbisMgr.elf` para o `elfldr` (porta `9021`) e abrir `http://<IP-DO-PS4>:7070` em qualquer navegador no PC, Mac, tablet ou celular na mesma rede local.

---

## Principais Funcionalidades

- **Visão Geral & Telemetria (`Início`)**
  - Leitura em tempo real da temperatura da APU (`sceKernelGetCpuTemperature`) com gráfico histórico em SVG (mínima, atual e máxima).
  - Monitoramento de partições e espaço livre (`getmntinfo`), jogo/aplicativo em execução (`TitleID`) e *uptime* do daemon.
  - **Biblioteca de Jogos & Apps:** lê os metadados diretamente de `param.sfo` (`/user/app` e `/system_data/priv/appmeta`), permitindo **Abrir** (`sceLncUtilLaunchApp`), **Fechar** (`sceLncUtilKillApp`) e **Desinstalar** (`sceAppInstUtilAppUnInstall`).
  - **QR Code offline** integrado no cabeçalho para abrir o painel instantaneamente no celular.

- **Gerenciador de Arquivos em Streaming (`Arquivos`)**
  - Navegação por `/data`, `/data/payloads`, `/user/av_contents`, `/mnt/usb0` e demais diretórios do console.
  - **Upload e Download em streaming (blocos de 64 KB):** consumo mínimo e constante de RAM (seguro mesmo com jogos abertos), com barra de progresso em tempo real, velocidade (`MB/s`), bytes enviados e cancelamento.
  - Operações completas: **Nova Pasta**, **Renomear / Mover**, **Copiar** (com proteção de inode `st_dev`/`st_ino` contra auto-cópia), **Apagar**, **Preview de imagens** inline e **Editor de texto integrado** (até `512 KB`, ideal para `.ini`, `.txt`, `.json` e `.log`).
  - **Download de pastas em `.zip`:** compactação *Store* com CRC-32 gerada em streaming direto para o navegador (até `512 MB` por pasta).

- **Instalador de PKG (`Instalar PKG`)**
  - Varredura automática de pacotes `.pkg` em `/data`, `/data/pkg`, `/mnt/usb0` e `/mnt/usb1`, lendo o cabeçalho `\x7fCNT` para exibir **Title ID**, **Content ID** e tamanho.
  - Fluxo **"Enviar & Instalar .PKG"** em 1 clique (faz o upload em streaming para `/data/` e inicia a instalação em seguida).
  - Execução assíncrona em *background thread* via `sceAppInstUtilAppInstallPkg`, com **Agendador pós-tarefa** (**Nada** ou **Tocar Bip** ao concluir).

- **Payloads & Autoloader (`Payloads` / `Autoloader`)**
  - Lista arquivos `.elf` e `.bin` em `/data/payloads` e os injeta diretamente no `elfldr` local (`127.0.0.1:9021`).
  - Fila de boot configurável salva em `/data/orbismgr/autoload.txt`, com trava automática de sessão (`/tmp/orbismgr_autoload.done`) para evitar execuções duplicadas no mesmo ciclo de boot.

- **Backup de Saves (`Saves`) & Galeria (`Mídia`)**
  - Lista os *saves* em `/user/home/*/savedata` resolvendo automaticamente o **nome do usuário local** (`username.dat`) e o **nome real do jogo** (`param.sfo`), com download em **`.zip`** em 1 clique e backup automático assíncrono em `/data/orbismgr/backups/<user>/<title_id>`.
  - Visualização e download de capturas de tela e clipes de vídeo em `/user/av_contents`.

- **Processos, Logs & Configurações (`Processos` / `Logs` / `Configurações`)**
  - Top 20 processos por uso de memória RAM (`sysctl` + `sceKernelGetAppInfo`) e logs internos em *ring buffer* na RAM (zero desgaste de escrita no HD/SSD).
  - **Controle Térmico Seguro:** inicia sempre em **`Stock (79 °C, Padrão Sony)`** — modo 100% passivo que não altera `/dev/icc_fan` no boot. Oferece perfis **Silencioso (`76 °C`)**, **Balanceado (`70 °C`)**, **Frio (`62 °C`)**, **Manual (`55–79 °C`)**, **Regras Automáticas por Jogo (`TitleID`)** (`/data/orbismgr/fan_rules.txt`) e **Alerta Térmico (`60–85 °C`)** com notificação na TV + bip.
  - **Limpeza Rápida** de arquivos temporários/instaladores em `/data`, **Tema Escuro/Claro**, **Command Palette (`Ctrl/Cmd + K`)**, notificações nativas na TV e menu de energia (**Tocar Bip**, **Reiniciar Console** com `sync()` e **Encerrar Daemon**).

---

## Arquitetura e Segurança

- **Binário único (~309 KB):** o frontend em React + Vite é compilado, comprimido com `gzip` (`scripts/embed_assets.py`) e embutido diretamente em `backend/include/assets.h` dentro do `OrbisMgr.elf`.
- **Backend C multithread leve:** servidor HTTP próprio com pool limitado (`MAX_WORKERS = 8`), *timeouts* de socket (`30s`), proteção contra `SIGPIPE` e buffers de streaming de `64 KB` para preservar a memória do PS4.
- **Proteções de sistema e hardware:**
  - Escrita e exclusão restritas exclusivamente a `/data/`, `/user/` e `/mnt/usb[0-7]/` (partições críticas como `/system` são bloqueadas, assim como segmentos `..` e escapes via symlinks).
  - Controle de ventoinha via `/dev/icc_fan` (`ioctl 0xC01C8F07`) limitado por software à faixa segura de `55 °C` a `79 °C` (nunca acima do padrão Sony), mantendo todas as proteções térmicas nativas do SYSCON.
  - Rotas de mutação (`/api/power`, `/api/fan`, `/api/notify`) exigem método `POST` para mitigar CSRF na rede local.

```text
orbis-manager/
├── Makefile                  # Build do OrbisMgr.elf (PS4) e OrbisMgr-host (simulador local)
├── scripts/
│   └── embed_assets.py       # Compacta frontend/dist em gzip para backend/include/assets.h
├── backend/
│   ├── include/              # Headers dos módulos C
│   └── src/
│       ├── main.c            # Entrypoint, helpers HTTP/URI e wrappers OrbisOS
│       ├── http_server.c     # Servidor HTTP concorrente (:7070) e roteador REST
│       ├── thermal.c         # Telemetria APU, /dev/icc_fan e regras por TitleID
│       ├── system_info.c     # Discos, processos, parser param.sfo, UserService e LncUtil
│       ├── file_mgr.c        # File manager em streaming 64 KB, editor, ZIP CRC-32 e limpeza
│       ├── payloads.c        # Cliente elfldr (:9021) e Autoloader com guard de boot
│       ├── pkg_mgr.c         # Scanner CNT e instalador assíncrono via SceAppInstUtil
│       └── log.c             # Ring buffer thread-safe de logs em RAM
└── frontend/
    ├── package.json
    ├── vite.config.js
    └── src/
        ├── App.jsx           # Interface SPA completa (Escuro/Claro, modais, XHR upload, QR)
        ├── index.css         # Design tokens e layout responsivo
        └── main.jsx
```

---

## Como Usar no PS4

### Pré-requisitos no Console
1. PS4 com *jailbreak* ativo (ex.: GoldHEN / HEN).
2. **Elf Loader (`elfldr`)** escutando na porta **`9021`** (já integrado em hosts como o `ArabPixel/WebKitty`).
3. Computador, celular ou tablet conectado à mesma rede local do PS4.

### Enviando o Payload
Envie o `OrbisMgr.elf` para o IP do console na porta `9021`:

```bash
nc -w 1 <IP_DO_PS4> 9021 < OrbisMgr.elf
```
*(Ou utilizando o SDK instalado: `make test PS4_HOST=<IP_DO_PS4>`)*

Uma notificação aparecerá na TV informando o endereço. Em seguida, abra no navegador:

```text
http://<IP_DO_PS4>:7070
```

> **Nota de rede:** o servidor HTTP não utiliza autenticação por senha na LAN (padrão de ferramentas locais de homebrew). Utilize apenas em redes locais confiáveis e nunca exponha a porta `7070` para a internet no roteador.

---

## Como Compilar do Código-Fonte

### Requisitos de Build
- [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) instalado e variável `PS4_PAYLOAD_SDK` definida no ambiente.
- `clang` / `lld` (para o SDK do PS4 e compilação local), `make`, `python3` e `Node.js` (`npm`).

### 1. Compilar o Payload para PS4 (`OrbisMgr.elf`)
```bash
cd frontend && npm install && cd ..
make
```

### 2. Rodar o Simulador Local no macOS / Linux (`OrbisMgr-host`)
Para desenvolver e testar toda a interface web e as rotas HTTP localmente sem precisar do PS4 (não requer `PS4_PAYLOAD_SDK`):
```bash
make host
./OrbisMgr-host
```
Depois acesse `http://127.0.0.1:7070` no navegador.

---

## Créditos e Referências

- **[John Törnblom / ps4-payload-dev](https://github.com/ps4-payload-dev)** — `ps4-payload-sdk` e `elfldr`.
- **[notmaj0r / ProsperoMgr](https://github.com/notmaj0r/ProsperoMgr)** — inspiração direta de interface, organização e fluxo de uso.
