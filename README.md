# Webcam Android

Transforma um celular Android em webcam para o computador. Câmera via Camera2, H.264 por hardware (MediaCodec) e transmissão por TCP.

```
Android                                 Mac
Camera2 -> MediaCodec (H.264) -> TCP -> receptor Swift (VideoToolbox) -> janela
                                                                      -> OBS Virtual Camera
```

Status: protótipo. O Mac funciona com OBS como ponte para outros apps. Windows e a câmera virtual nativa estão em planejamento (ver `windows-receiver/PLAN.md`).

## Estrutura

| Arquivo | Papel |
|---|---|
| `app/.../CameraEngine.kt` | Camera2, encoder H.264 com surface de entrada, preview e acompanhar rosto |
| `app/.../StreamService.kt` | Serviço em primeiro plano: câmera, encoder, servidor, wake lock e Wi-Fi lock |
| `app/.../FrameServer.kt` | Protocolo WCM1, um cliente, descarte de backlog com retomada em keyframe |
| `app/.../Capabilities.kt` | Consulta o que a câmera e o encoder suportam |
| `app/.../AppSettings.kt` | Preferências, predefinições de resolução (4K, 2K, 1080p, 720p) e bitrate automático |
| `app/.../MainActivity.kt` | Tela principal: preview, status e abertura do painel de ajustes |
| `app/.../SettingsSheet.kt` | Painel de ajustes: câmera, resolução, fps, zoom, exposição, lanterna, estabilização, acompanhar rosto e conexão |
| `mac-receiver/main.swift` | Receptor macOS: decodifica e mostra o vídeo numa janela |
| `windows-receiver/` | Planejamento e instruções para o receptor Windows (ainda não implementado) |

## Protocolo

- Handshake: `WCM1`
- Pacote: `[int32 len][uint8 flags][int64 ptsUs][payload Annex-B]`, big-endian
- `flags`: bit0 = keyframe, bit1 = config (SPS/PPS)

## Build do app Android

1. Requisitos: Android 8.0+ (API 26), JDK 17 e Android SDK.
2. Build de debug:

   ```sh
   ./gradlew assembleDebug
   ```

3. Instale num aparelho físico (o emulador não tem câmera H.264 real):

   ```sh
   adb install -r app/build/outputs/apk/debug/app-debug.apk
   ```

## Build do receptor (Mac)

```sh
cd mac-receiver
swiftc -O main.swift -o webcam-receiver
```

## Uso

1. No celular, ative a **depuração USB** e aceite a autorização do computador.
2. Conecte por USB e rode no computador:

   ```sh
   adb forward tcp:9000 tcp:9000
   ./webcam-receiver 127.0.0.1 9000
   ```

3. Abra o app no celular. A transmissão começa sozinha, na maior resolução disponível.
4. Ajustes: botão no canto inferior direito. Trocar câmera, resolução, fps ou a opção "Somente USB" reinicia a transmissão na hora. Zoom, exposição, lanterna e estabilização valem na hora.
5. Para parar, feche o app. Não há botão de parar.

## Limitações conhecidas

- **Não aparece como câmera nativa no Zoom, Meet ou FaceTime.** No Mac, a ponte é o OBS Virtual Camera capturando a janela do receptor. A câmera virtual nativa depende de uma extensão de sistema assinada.
- **Conexão só por USB.** O modo Wi-Fi existe na configuração, mas ainda não foi validado de ponta a ponta.
- **Acompanhar rosto é recorte digital.** A câmera não se move; o app desloca o recorte dentro do sensor e exige zoom de pelo menos 1,5×. Depende da detecção de rosto do hardware.
- Zoom digital limitado a 8×.
- A resolução máxima depende do que o encoder do aparelho aceita (H.264 nível 5.2, ~9,4 Mpx). A lista de predefinições mostra só o que a câmera oferece de fato.
- Se o celular entrar em modo de espera, a transmissão para até a tela ser acordada.
