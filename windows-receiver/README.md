# Prévia da webcam Android no Windows

Receptor C++ para Windows 10 22H2 x64 e Windows 11 x64. Esta fase entrega uma janela Win32 com vídeo recebido por USB. Os quadros são decodificados pelo Media Foundation em NV12 e convertidos para a prévia.

## Compilar e abrir

Use MSVC x64 (Visual Studio 2022) com o Windows SDK. Com o Xiaomi conectado, a depuração USB autorizada e o app Android transmitindo, execute na pasta `windows-receiver`:

```powershell
.\build.cmd
adb devices
adb forward tcp:9000 tcp:9000
.\build\webcam-android.exe
```

O título mostra a resolução visível e a taxa calculada a partir dos timestamps dos quadros decodificados. A janela tenta reconectar automaticamente quando a transmissão para. O app Android aceita um cliente por vez, então feche a prévia antes de executar a sondagem.

## Testar sem celular

Use Python 3 e um arquivo H.264 Annex-B com delimitadores de unidades de acesso. O FFmpeg pode gerar um arquivo:

```powershell
ffmpeg -f lavfi -i testsrc2=size=1280x720:rate=30 -t 3 -c:v libx264 -tune zerolatency -x264-params aud=1:repeat-headers=1 -pix_fmt yuv420p -f h264 exemplo.h264
python .\replay.py --clip 30 exemplo.h264
```

Em outro terminal, abra a prévia ou execute a sondagem sem janela:

```powershell
.\build\webcam-android.exe --port 9001
.\build\webcam-android.exe --port 9001 --probe 60
```

Execute uma das duas linhas por vez. Para testar uma mudança de formato na mesma conexão, passe mais de um par `--clip FPS ARQUIVO` ao servidor.

## Estado do driver (Windows 10 22H2, build 19045)

- A fonte COM (`source\camera_source.cpp`) compila em `build\webcam-source.dll`. Ela recebe o H.264 do celular pelo receptor da prévia (porta 9000, com `adb forward`) e publica NV12 1280×720 a 30 fps. Sem celular, publica um padrão sintético.
- O pacote PnP usa o INF em `build\driver`, com `AddService` para o reflector UMDF. Não usa `WUDFRD.inf`, que só existe no Windows 11.
- O catálogo precisa ser assinado por um certificado que a máquina confie. Em laboratório, use um certificado de teste e ative `testsigning` (exige reinício). Para distribuição, a assinatura ainda precisa de decisão (ver PLAN.md).
- Instalar e desinstalar, em PowerShell na pasta `windows-receiver`:

```powershell
.\install.ps1      # usa build\driver; pede elevação uma vez; reverte se falhar
.\uninstall.ps1    # remove o nó do dispositivo, os pacotes e a CLSID do produto
```

Os logs ficam em `%ProgramData%\AndroidWebcam`.

- Limitação conhecida: o `adb forward tcp:9000 tcp:9000` some quando o servidor adb reinicia ou o cabo é reconectado. Sem ele, a fonte cai para o padrão sintético. A reconexão automática do encaminhamento ainda não foi resolvida.

## Windows 11 (não testado)

`win11\virtual-camera.exe install "<caminho absoluto>\webcam-source.dll"` registra a CLSID no HKLM e cria uma câmera de software de duração de sistema com `MFCreateVirtualCamera`. `virtual-camera.exe remove` desfaz o registro. Compilado contra o SDK 26100, mas ainda não executado: falta uma máquina Windows 11 para validar.
