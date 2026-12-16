# Patchb@y — REALTIMEProject

Mixer / patchbay de áudio e roteador MIDI para Windows, com driver ASIO virtual. 

Áudio e MIDI numa só janela, em tempo real.

![Patchb@y](images/patchbay.png)

**[Baixar a versão mais recente](https://github.com/Catatonic-Phobos/Realtime-Project/releases/latest)**

Requer Windows 10 ou 11, 64 bits. Baixe o `Patchbay-Setup-X.Y.Z.exe` e execute. O instalador cuida do Visual C++ Runtime e oferece o VB-Cable e o loopMIDI (precisam de internet). Depois de instalado, o Patchb@y fica na bandeja do Windows, inicia com o sistema e avisa quando há versão nova.

## Áudio

### Multi-In e Multi-Out
- Vários **IN** (entradas) e **OUT** (saídas) ao mesmo tempo, cada um com fader, mute e medidor em dB.
- Cabos livres entre entradas e saídas: um IN pode alimentar várias saídas e uma saída pode receber vários INs.
- Driver **ASIO virtual "Patchb@y"** para DAWs e programas de stream/live: até 32 canais de entrada e 16 de saída (pares estéreo), mais o canal **Return**.
- Para usar na DAW (ex.: Reaper): Options > Preferences > Audio > Device > ASIO > **Patchb@y**. Já sai funcionando, mas cada canal pode ser escolhido como entrada ou saída personalizada.

### IN Exclusive e OUT Exclusive
- As interfaces de áudio são abertas em **WASAPI Exclusive**: o Patchb@y fala direto com o hardware, sem o mixer do Windows no meio, com latência mínima.
- Vale para entradas (**IN Exclusive**) e saídas (**OUT Exclusive**). O botão **MASTER** mostra quantos streams conseguiram o modo exclusivo.
- O formato é negociado automaticamente com o dispositivo (16 bits primeiro, depois 24, 32 e float).
- Para habilitar: em Som do Windows > Propriedades > Avançado, marque "Permitir que aplicativos assumam o controle exclusivo" em cada interface. Dispositivo que recusa continua funcionando em modo compartilhado.
- Cabos virtuais (VB-Audio) e a saída que o RETURN escuta rodam sempre em modo compartilhado, para que programas do Windows possam tocar neles.

### Processamento em tempo real
- Todo o processamento interno é em **ponto flutuante de 32 bits**; a conversão para a profundidade de bits do dispositivo acontece só na borda, na entrada e na saída. Com a resolução do ponto flutuante, a profundidade de bits do caminho interno não altera o som de forma audível.
- DSP **contínuo, sem latência adicional**: não usa look-ahead nem buffers extras, e os ajustes são suavizados para não gerar estalos.

### Efeitos DSP direto nos canais
- **EQ de 8 bandas** por strip (33, 66, 333, 666, 1111, 3333, 6666 e 11111 Hz).
- **Gate / expansor (VIBE) nos INs:** expansor suave com dois perfis, *Old/IS/KOOl* (Vintage Studio, -60 dB) e *H1-SocietY* (Hi-Tech Studio, -38 dB).
- **Compressor / limitador nos OUTs:** RATIO de 1,5:1 a 20:1 e AUTO (limitador), THRESH de 0 dB (desligado) a -30 dB, MAKEUP AUTO ou de -12 a +12 dB. No AUTO o ganho de make-up acompanha o threshold, então o volume máximo não muda.
- **Afinador (tuner)** por canal.
- Os efeitos atuam no caminho do monitor; o sinal enviado para a DAW continua limpo.
- Nos OUTs há um **cadeado** entre os faders L e R: travado, os dois se movem juntos mantendo a distância.

## MIDI

### Multi-In e Multi-Out
- Até **64 entradas e 64 saídas** MIDI, 3 visíveis por lado e o resto por barra de rolagem.
- Cada entrada lista as saídas que alimenta e cada saída lista as entradas que recebe (a mesma rota vista dos dois lados). Uma entrada pode ir para várias saídas e vice-versa.
- Entradas por **rede (RTP-MIDI, UDP 5004 e 5006**, ex.: `rtpmidid`) ou por portas MIDI do Windows. O loopMIDI fornece as portas virtuais que a DAW escuta.
- Cada rota escolhe entre **MIDI ALL** e uma lista de canais (1 a 16). Clock, start/stop e SysEx passam sempre.
- O patch MIDI é salvo automaticamente.

Os botões **AUDIO** e **MIDI** no cabeçalho mostram ou escondem cada painel.
