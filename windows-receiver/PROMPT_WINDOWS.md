# Handoff para o Windows 11: webcam Android

Cole este documento numa sessão de assistente de código (ex.: Claude Code) rodando **dentro do Windows 11**, dentro da pasta `windows-receiver/`. Ele é autocontido: contém o que já foi feito, o que falta e as regras de trabalho.

---

## 1. Objetivo do produto

Transformar um celular Android (Xiaomi, MIUI) numa webcam do computador, no estilo Camo, DroidCam ou XSplit Connect: o usuário instala, conecta e a câmera aparece para navegadores, Teams, Zoom e OBS, sem configurar nada além do necessário.

Neste Windows, o alvo é a parte **receptor + câmera virtual**. O celular já transmite.

## 2. O que já existe (não reescreva)

### 2.1 App Android (`app/`, concluído e funcionando no Xiaomi)
- Abrir o app inicia a transmissão automaticamente. Não há botão de parar. Fechar o app encerra a transmissão.
- Pipeline: Camera2 → MediaCodec H.264 (superfície de entrada) → servidor TCP.
- Servidor em `127.0.0.1:9000` (padrão "Somente USB" ligado). Um cliente por vez.
- Encoder observado no Xiaomi: `OMX.qcom.video.encoder.avc`. Foi necessário definir `KEY_COLOR_FORMAT = COLOR_FormatSurface`.
- Resolução: o app só oferece tamanhos que o H.264 nível 5.2 aceita (≤ 36 864 macroblocos, ~9,4 Mpx). Acima disso o encoder reduz o bitrate sem avisar e a imagem borra.
- Predefinições de resolução no painel: 4K, 2K, 1080p, 720p, escolhidas a partir do que a câmera oferece. Fps: chips, com 30 como padrão quando disponível.
- Bitrate automático: ~0,2 bit por pixel por quadro (4K30 ≈ 50 Mbps), limitado ao máximo do encoder. Não existe mais controle manual de bitrate.
- Controles: zoom, exposição, lanterna, estabilização eletrônica e "acompanhar rosto" (recorte digital, zoom mínimo de 1,5×). Esses valem na hora.
- Trocar câmera, resolução, fps ou a opção Somente USB reinicia a transmissão automaticamente. Não há botão "Aplicar".
- Interface: tema escuro, pill de status com ponto colorido (verde ao vivo, vermelho com erro, cinza parado), botão de ajustes em painel lateral.
- Pendências do app: o painel ainda pode mostrar só 1080p e 720p para a câmera frontal (ela não tem 4K nem 2K). Uma predefinição 1080p apareceu como 2400×1080, que não é 16:9. O README ainda descreve a UX antiga.

### 2.2 Protocolo de transporte (não mude o lado Android)
- Handshake: o cliente recebe a string ASCII `WCM1` (4 bytes) logo na conexão.
- Pacote: `[int32 len][uint8 flags][int64 ptsUs][payload]`, todos **big-endian**.
- `flags`: bit0 = keyframe; bit1 = config (SPS/PPS).
- Payload: H.264 em **Annex-B** (start codes `00 00 00 01`). O pacote de config chega antes do primeiro keyframe.
- Cliente lento: o servidor descarta o backlog e recomeça no próximo keyframe.
- Referência de comportamento do cliente: `mac-receiver/main.swift`, que faz a leitura do protocolo (~linhas 240–260) e a conversão Annex-B → AVCC. Use como guia, não copie a parte do VideoToolbox.

### 2.3 Receptor Mac (`mac-receiver/main.swift`, funciona)
- Decodifica com VideoToolbox e mostra numa janela `Webcam Android · host:porta · WxH · N fps`.
- A câmera virtual no Mac hoje é o **OBS Virtual Camera**, que captura essa janela. A extensão nativa do Mac está planejada, mas não feita.

### 2.4 Transporte USB
- O celular conecta por USB. No PC: `adb forward tcp:9000 tcp:9000`.
- Isso exige depuração USB no celular. Pareamento por Wi-Fi ainda não foi implementado (é o próximo passo do lado Android, junto com a versão do Mac).

## 3. Contexto do ambiente
- Este Windows é um **Boot Camp** de um MacBook (partição de 310 GB). O macOS e o Windows não rodam ao mesmo tempo.
- Não há Git neste projeto ainda. Não faça commit sem pedir.
- Não existe Xcode no Mac, nem há previsão de instalar. Isso não afeta o Windows.
- O usuário tem conta Apple Developer e conta Google Play. Para Windows, a decisão de certificado de assinatura de código **ainda não foi tomada**. Não assuma que existe.

## 4. Decisões já tomadas (não reabra)
- **Windows 11 (build 22000+) é o único alvo.** Windows 10 fica fora do escopo deste ciclo.
- **C++** para a parte COM e Media Foundation. Não use C# para a câmera virtual.
- **Câmera virtual via `MFCreateVirtualCamera`** (Media Foundation, user-mode, sem driver de terceiros). Não use DirectShow.
- **Sem OBS** no caminho do Windows.
- Não toque em `app/` nem em `mac-receiver/`. Trabalhe só em `windows-receiver/`.

## 5. O que precisa ser feito no Windows

### Fase 0: ambiente (começar aqui)
- `winver`: confirme build 22000 ou superior. Se for Windows 10, pare e me avise.
- `adb version`: se não existir, instale o Android platform-tools e coloque no PATH.
- `adb devices`: o celular precisa aparecer como `device`. Se aparecer `unauthorized`, peça para o usuário aceitar a depuração USB no celular. Se não aparecer, o driver USB da Xiaomi está faltando.
- Espaço livre: `Get-PSDrive C | Select-Object Used,Free`.
- Ferramentas de build: confirme se o Visual Studio Build Tools (carga C++) ou CMake + MSVC estão instalados. Se não, **avise antes de baixar**, porque é um download grande.
- Com o app Android aberto e a transmissão ativa, rode `adb forward tcp:9000 tcp:9000`.
- **Pare aqui e reporte** a versão do Windows, o status do adb e o espaço livre.

### Fase 1: receptor decodificador (sem câmera virtual)
- Programa C++ que conecta em `127.0.0.1:9000`, lê o protocolo da seção 2.2, decodifica H.264 com o decoder do Media Foundation (`CLSID_CMSH264DecoderMFT`) e mostra o vídeo numa janela simples.
- Título da janela: `Webcam Android · 127.0.0.1:9000 · WxH · N fps`, como no Mac.
- Teste sem celular antes, se possível: um servidor de teste que envia um arquivo H.264 Annex-B no mesmo protocolo.
- Critério: a janela mostra o vídeo do celular com resolução e fps corretos.

### Fase 2: fonte de mídia COM
- DLL que implementa `IMFMediaSource`, `IMFMediaStream` e `IMFMediaEventGenerator`. Entrega NV12 ao pipeline, com resolução e fps do stream recebido.
- Registre a CLSID da fonte. Descubra e me informe se `HKCU` basta ou se precisa de `HKLM` (administrador).

### Fase 3: câmera virtual
- `MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System, MFVirtualCameraAccess_AllUsers, "Webcam Android", "{CLSID}", ...)`.
- Confirme que aparece no Gerenciador de Dispositivos e no app Câmera do Windows.
- Confirme o navegador e Teams/Zoom.
- Se `E_ACCESSDENIED`: verifique `Configurações > Privacidade e segurança > Câmera`. Me conte o texto exato do erro.

### Fase 4: instalador
- `install.ps1`: registra a DLL, cria a câmera virtual e verifica o adb. Pede UAC uma vez.
- `uninstall.ps1` simétrico.
- Não assine nada sem perguntar. A assinatura de código depende de decisão do usuário.

## 6. Regras de trabalho
- Não execute comandos destrutivos (formatar, apagar partições, alterar boot, desligar proteção do sistema).
- Antes de instalar software grande (Build Tools, drivers), **pergunte**.
- Antes de alterar o registro fora da câmera virtual, **pergunte**.
- Se encontrar bloqueio de permissão, privacidade ou assinatura, **pare** e me mostre o erro completo antes de contornar.
- Não coloque tokens, senhas ou dados pessoais nos arquivos do projeto.
- Ao final de cada fase, reporte: arquivos alterados, saída exata dos comandos de build e teste (copie, não resuma) e o que **não** foi validado.

## 7. Limites que o usuário precisa saber
- Não existe ainda pareamento sem depuração USB. Para o Windows, isso significa que o usuário precisa ativar depuração USB no celular.
- A instalação na máquina de outras pessoas precisa de assinatura de código, senão o SmartScreen avisa. Isso depende de decisão do usuário.
- Este handoff foi escrito no Mac. Nada de Windows foi compilado nem testado.

Comece pela **Fase 0** e pare para reportar.
