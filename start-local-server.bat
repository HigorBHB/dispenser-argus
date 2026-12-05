@echo off
setlocal EnableExtensions
cd /d "%~dp0"

set "PORT=5500"
REM localhost + FileProtocolHandler evita problemas do browser embutido do editor.
set "URL=http://localhost:%PORT%/cadastro.html"

where py >nul 2>nul
if %errorlevel%==0 (
  set "PY=py"
  goto FOUND_PY
)
where python >nul 2>nul
if %errorlevel%==0 (
  set "PY=python"
  goto FOUND_PY
)

echo Python nao encontrado no PATH.
echo Instale Python 3 e tente novamente.
pause
exit /b 1

:FOUND_PY

REM Se ja existir servidor saudavel na porta, reutiliza.
call :check_health
if %errorlevel%==0 goto OPEN_BROWSER

REM Tenta subir o servidor em processo separado com janela visivel para facilitar diagnostico.
powershell -NoProfile -Command "Start-Process -FilePath '%PY%' -ArgumentList '-u local_server.py' -WorkingDirectory '%cd%' -WindowStyle Normal" >nul 2>nul

REM Evita "chrome-error" / frame inseguro: o browser so abre quando a porta estiver a escuta.
call :wait_for_port
if errorlevel 1 (
  echo Aviso: nao foi possivel confirmar a porta %PORT% a tempo. Verifique a janela "Argus local server" e abra manualmente %URL%
)

:OPEN_BROWSER
echo Servidor local iniciado. Abrindo: %URL%
REM Abre no browser predefinido do sistema (nao use "Simple Browser" do Cursor para este URL).
rundll32 url.dll,FileProtocolHandler "%URL%"
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath '%URL%'"
)
endlocal
goto :EOF

:check_health
powershell -NoProfile -Command "try { $r = Invoke-WebRequest -UseBasicParsing 'http://127.0.0.1:%PORT%/api/health' -TimeoutSec 2; if ($r.StatusCode -eq 200) { exit 0 } else { exit 1 } } catch { exit 1 }"
exit /b %errorlevel%

:wait_for_port
set /a _tries=0
:wait_again
powershell -NoProfile -Command "try { $c = New-Object System.Net.Sockets.TcpClient; $c.Connect('127.0.0.1', %PORT%); $c.Close(); exit 0 } catch { exit 1 }"
if %errorlevel%==0 exit /b 0
set /a _tries+=1
if %_tries% GTR 45 (
  exit /b 1
)
timeout /t 1 /nobreak >nul
goto wait_again
