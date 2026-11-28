# Копирование файлов игры и шрифтов на карту памяти Vita (смонтирована как M:).
#
# Структура на карте (см. main.cpp, kVitaDataRoot = ux0:data/shadowkey):
#   M:\data\shadowkey\game\       <- English install: system/apps/6r51 целиком
#   M:\data\shadowkey\game-rus\   <- то же + 6 файлов русского оверлея поверх
#   M:\data\shadowkey\fonts\      <- Ceurope.gdr, Browsereur.gdr
#   M:\data\shadowkey\language.txt <- "eng" или "rus"
#
# Пути к образам игры берутся из переменных ниже — подставьте свои,
# если у вас они лежат не в стандартном месте.

param(
    [string]$GameRoot = 'F:\PS Vita\1.6.3\Новая папка',
    [string]$VitaRoot = 'M:\data\shadowkey',
    [string]$FontDir  = ''   # папка с Ceurope.gdr / Browsereur.gdr; пусто = не копировать
)

$ErrorActionPreference = 'Stop'

$eng = Join-Path $GameRoot 'The_Elder_Scrolls_Travels_Shadowkey'
$rus = Join-Path $GameRoot 'The_Elder_Scrolls_Travels_Shadowkey_RUS'

if (-not (Test-Path $eng)) { throw "Не найдена английская установка: $eng" }
if (-not (Test-Path $VitaRoot)) { New-Item -ItemType Directory -Path $VitaRoot | Out-Null }

# --- game/ : английское дерево system/apps/6r51 --------------------------
$engSrc = Join-Path $eng 'system\apps\6r51'
if (-not (Test-Path $engSrc)) { throw "Не найдено $engSrc" }
Write-Host "Копирую английскую базу -> $VitaRoot\game"
robocopy $engSrc (Join-Path $VitaRoot 'game') /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy (eng) завершился с кодом $LASTEXITCODE" }

# --- game-rus/ : та же база + русский оверлей поверх ---------------------
Write-Host "Копирую русскую ветку -> $VitaRoot\game-rus"
robocopy (Join-Path $VitaRoot 'game') (Join-Path $VitaRoot 'game-rus') /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy (base copy) завершился с кодом $LASTEXITCODE" }

$rusOverlay = Join-Path $rus 'System\Apps\6R51'
if (-not (Test-Path $rusOverlay)) { throw "Не найден русский оверлей: $rusOverlay" }
robocopy $rusOverlay (Join-Path $VitaRoot 'game-rus') /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy (rus overlay) завершился с кодом $LASTEXITCODE" }

# --- fonts/ --------------------------------------------------------------
if ($FontDir -and (Test-Path $FontDir)) {
    Write-Host "Копирую шрифты -> $VitaRoot\fonts"
    $fonts = Join-Path $VitaRoot 'fonts'
    if (-not (Test-Path $fonts)) { New-Item -ItemType Directory -Path $fonts | Out-Null }
    foreach ($f in 'Ceurope.gdr', 'Browsereur.gdr') {
        $src = Join-Path $FontDir $f
        if (Test-Path $src) { Copy-Item $src $fonts -Force }
        else { Write-Warning "Нет шрифта: $src" }
    }
} else {
    Write-Warning "Папка со шрифтами не указана (-FontDir) — пропускаю. Шрифты: $VitaRoot\fonts\Ceurope.gdr"
}

# --- language.txt --------------------------------------------------------
if (-not (Test-Path (Join-Path $VitaRoot 'language.txt'))) {
    Set-Content -Path (Join-Path $VitaRoot 'language.txt') -Value 'eng' -NoNewline -Encoding ascii
}
Write-Host "Язык по умолчанию: $((Get-Content (Join-Path $VitaRoot 'language.txt')))"
Write-Host "Готово: $VitaRoot"
