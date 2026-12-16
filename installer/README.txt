Clawdmeter — instalador do daemon (self-contained)
===================================================

Esta pasta carrega tudo que uma máquina nova precisa para rodar o daemon do
Clawdmeter (o programa que lê seu uso do Claude Code e envia pro dispositivo
por Bluetooth). É autossuficiente: copie a pasta inteira para o computador
(pendrive, nuvem, AirDrop, o que for) e rode o instalador do seu sistema.
Não precisa clonar o repositório. Precisa de internet só durante a instalação
(o pip baixa as dependências Python listadas em daemon/requirements-*.txt).

IMPORTANTE: copie a pasta para o disco local antes de rodar — o instalador
cria um ambiente Python (venv) que precisa viver no disco, não num pendrive.

INSTALAR
--------
  macOS    : abra o Terminal nesta pasta e rode:   ./install-mac.sh
  Linux    : abra um terminal nesta pasta e rode:   ./install.sh
  Windows  : clique direito em install-windows.ps1 -> "Executar com PowerShell"
             (ou: powershell -ExecutionPolicy Bypass -File install-windows.ps1)

Siga os prompts. No fim, pareie o Clawdmeter uma vez nas configurações de
Bluetooth do sistema, se ainda não tiver feito.

RESETAR / REINICIAR O DAEMON
----------------------------
  macOS    : ./daemon/reset-macos.sh   (reinicia o tray/daemon; útil quando
             ele fica preso rodando código antigo — ver README-macos.md)
  Windows  : use o menu do ícone na bandeja (tray) para sair e reabrir; o
             install-windows.ps1 re-registra o autostart se rodado de novo.

DOCUMENTAÇÃO
------------
  daemon/README-macos.md    — passo a passo e troubleshooting (macOS)
  daemon/README-windows.md  — passo a passo e troubleshooting (Windows)
  daemon/config.example     — formato do arquivo de config (chime, clock, tokens)
