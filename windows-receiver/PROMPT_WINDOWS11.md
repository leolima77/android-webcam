# Prompt para continuar a webcam Android no Windows 11

Você está continuando o desenvolvimento da webcam virtual Android no Windows 11 x64 (build 22000 ou superior). Trabalhe na branch `feat/windows-receiver`, em `windows-receiver/`. Leia `windows-receiver/PLAN.md`, `windows-receiver/PROMPT_WINDOWS.md`, `windows-receiver/README.md` e este prompt. Não altere `app/` nem `mac-receiver/`.

## O que já está pronto (validado no Windows 10 22H2, build 19045)

- `source\camera_source.cpp`: fonte COM (`IMFMediaSourceEx`, `IMFMediaStream`, `IKsControl`, `IMFGetService`) que recebe o H.264 do celular pelo receptor (porta 9000, via `adb forward`), converte para NV12 1280×720 com letterbox e entrega 30 fps. Sem celular, entrega um padrão sintético. Compila em `build\webcam-source.dll` com `build.cmd`.
- `source\selftest.cpp`: carrega a DLL em processo local sem registrar nada. Use `build\source-selftest.exe build\webcam-source.dll` para validar a fonte antes de qualquer registro no sistema.
- Windows 10: camera validada no Frame Server e no navegador (webcamtests.com), com o celular conectado.
- `win11\virtual-camera.cpp`: ferramenta que registra a CLSID `{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}` no HKLM, apontando para a DLL, e cria a câmera com `MFCreateVirtualCamera` (fonte de software, `MFVirtualCameraLifetime_System`, `MFVirtualCameraAccess_AllUsers`, nome "Webcam Android"). `virtual-camera.exe remove` desfaz o registro e a câmera. Compila sem erros nem avisos, mas **ainda não foi executada**.

## O que falta no Windows 11

1. **Pré-requisitos:** Visual Studio 2022 com MSVC x64 e Windows SDK 10.0.26100 (ou o SDK instalado). Não precisa de WDK nem de driver no Windows 11. Instale o Android platform-tools se for usar o celular.
2. **Build:** rode `.\build.cmd` em `windows-receiver`. Confirme que `build\webcam-source.dll` e `build\source-selftest.exe` foram gerados e que `build\source-selftest.exe build\webcam-source.dll` dá PASS.
3. **Compilar a ferramenta** (se `build\virtual-camera.exe` não existir): a partir de `windows-receiver\win11`, use `cl /nologo /std:c++20 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fo..\build\ virtual-camera.cpp /Fe..\build\virtual-camera.exe /link mfplat.lib mfuuid.lib ole32.lib advapi32.lib` dentro do Developer Command Prompt.
4. **Local estável da DLL:** copie `webcam-source.dll` para um caminho que o serviço do Frame Server consiga ler, por exemplo `C:\Program Files\AndroidWebcam\webcam-source.dll`. Não use uma pasta do perfil do usuário. A cópia exige elevação.
5. **Instalar (elevado):** `build\virtual-camera.exe install "C:\Program Files\AndroidWebcam\webcam-source.dll"`. Confirme que o comando termina com código 0 e a mensagem de instalação.
6. **Validar a câmera:**
   - Abra o app Câmera do Windows e confira se "Webcam Android" aparece.
   - Abra https://webcamtests.com/ e selecione a câmera.
   - Com o app Webcam Android aberto no celular e o `adb forward tcp:9000 tcp:9000` ativo, confira se a imagem do celular aparece. Sem celular, deve aparecer o padrão sintético.
   - Verifique se o Teams e o Zoom, se instalados, veem a câmera.
7. **Persistência:** reinicie o Windows e confira se a câmera continua na lista sem reinstalar. Registre o que aconteceu.
8. **Remoção:** `build\virtual-camera.exe remove` (elevado). Confirme que a câmera some do app Câmera e que a chave `HKLM\SOFTWARE\Classes\CLSID\{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}` foi apagada.
9. **Riscos a verificar:**
   - O `adb forward` some quando o servidor adb reinicia ou o cabo é reconectado. A fonte não recria o encaminhamento, então a câmera volta ao padrão sintético até alguém rodar `adb forward` de novo. Anote se isso se repetir e não resolva sem decisão.
   - O receptor usa a porta 9000 e o Android aceita um cliente TCP por vez. Feche a prévia `webcam-android.exe` antes de testar a câmera.
   - Se `MFCreateVirtualCamera` falhar com acesso negado, verifique `Configurações > Privacidade e segurança > Câmera` e a elevação do prompt. Preserve o texto exato do erro.

## Como trabalhar

- Não altere o caminho do Windows 10 (`install.ps1`, `uninstall.ps1`, INF e o pacote PnP) sem registrar a mudança. Ele está validado e é o que o usuário já usa.
- Peça autorização antes de: instalar ou remover a câmera, copiar a DLL para `C:\Program Files`, alterar o HKLM, desligar ou alterar qualquer proteção do sistema, ou reiniciar a máquina.
- Não commite certificados, chaves, binários ou logs. A pasta `build\` já está ignorada.
- Ao final, reporte: arquivos alterados, saída exata dos comandos de build e teste (copie, não resuma), resultado de cada item da lista de validação e o que **não** foi validado.
- Faça commit ou push só se o usuário pedir.
