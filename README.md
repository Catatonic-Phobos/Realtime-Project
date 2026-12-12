# Patchb@y — REALTIMEProject

Mixer / patchbay de áudio e roteador MIDI para Windows, com driver ASIO virtual.

**[Baixar a versão mais recente](https://github.com/Catatonic-Phobos/Realtime-Project/releases/latest)** (1.5 beta)

## O que faz

**Áudio**
- Cabos entre entradas e saídas, com fader, mute e medidor por canal.
- Equalizador de 8 bandas por strip (33, 66, 333, 666, 1111, 3333, 6666 e 11111 Hz), só no caminho do monitor; o que vai para a DAW continua limpo.
- Afinador (tuner) por canal, na telinha do painel MIDI.
- Driver ASIO virtual "Patchb@y" para usar na DAW (por exemplo, Reaper).

**MIDI**
- Até 64 entradas e 64 saídas, 3 visíveis por lado e o resto por barra de rolagem; cada entrada lista as saídas que alimenta e vice-versa.
- Entradas por rede (RTP-MIDI, UDP 5004 e 5006, por exemplo `rtpmidid`) ou por portas MIDI do Windows.
- Cada rota escolhe entre **MIDI ALL** e uma lista de canais (1 a 16). Clock, start/stop e SysEx passam sempre.

Os botões **AUDIO** e **MIDI** no cabeçalho mostram ou escondem cada painel.

## Instalação

Requer Windows 10 ou 11, 64 bits.

Baixe o `Patchbay-Setup-X.Y.Z.exe` na página de releases e execute. 

https://github.com/Catatonic-Phobos/Realtime-Project/releases/latest

O instalador cuida do Visual C++ Runtime e oferece o VB-Cable e o loopMIDI (os dois precisam de internet).

Depois de instalado, o Patchb@y fica na bandeja do Windows e inicia junto com o sistema. Quando há versão nova, ele pergunta ao iniciar se você quer atualizar.

## Uso em DAW e programas de Stream e Lives

Options > Preferences > Audio > Device > ASIO > **Patchb@y**.

Ele automaticamente já sai funcionando, mas caso precisar usar ele como Input ou Output personalizado, ele roda como driver ASIO normalmente.

## Compilar (Usuários avançados) - NÃO NECESSÁRIO.

Requer Visual Studio com C++ e CMake. O instalador requer também o NSIS 3.

```
cmake -B build -A x64
cmake --build build --config Release
installer\build_installer.bat
```

## Pastas

| Pasta | Conteúdo |
|---|---|
| `src/` | aplicativo, driver ASIO e motores de áudio e MIDI |
| `installer/` | instalador NSIS |
| `tests/` | testes do MIDI e da interface |
