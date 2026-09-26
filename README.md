# Image Converter

Отдельная программа для настоящей конвертации PNG, JPG, JPEG и WebP в JPEG.

## Поведение

- выбирается одна картинка или папка вместе со всеми подпапками;
- формат определяется по содержимому файла, а не только по расширению;
- EXIF-поворот применяется при чтении;
- прозрачность заменяется белым фоном;
- ширина и высота в пикселях не меняются;
- JPEG сохраняется с качеством 95 и оптимизированной таблицей кодирования;
- настоящие `.jpg` и `.jpeg` не пережимаются повторно, поэтому их EXIF
  (дата съёмки, камера) остаётся нетронутым;
- исходники не удаляются и не перезаписываются;
- при конфликте имён создаётся `имя_converted.jpg`, затем `имя_converted_2.jpg`
  и так далее;
- в каждый созданный JPEG записывается комментарий `ConvertedFrom: <имя исходника>`,
  поэтому повторная обработка той же папки пропускает уже сконвертированные
  файлы и не плодит копии (JPEG от версий без этой метки не распознаются);
- у анимированного WebP сохраняется только первый кадр, итоговое окно
  предупреждает об этом;
- EXIF из PNG и WebP в JPEG не переносится;
- обработку можно отменить в любой момент: файл, на котором нажата отмена,
  не создаётся.

## Windows

Программа собирается на Qt 5.15 для Windows 10 1607 и более новых 64-битных
версий Windows. Готовый установщик не требует Qt, Visual C++ или прав
администратора.

- `build-windows.ps1` — сборка и автоматические тесты;
- `package-windows.ps1` — переносимый ZIP и единый установщик;
- `windows-toolchain.ps1` — поиск MSYS2/Qt и Inno Setup для обоих скриптов.

## Сборка с нуля

Компилятор, Qt и Inno Setup в репозиторий не входят, их нужно установить один раз.

1. **MSYS2** — <https://www.msys2.org/> (или `winget install MSYS2.MSYS2`),
   путь по умолчанию `C:\msys64`. В терминале «MSYS2 UCRT64» выполнить:

   ```sh
   pacman -Syu
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-qt5-base mingw-w64-ucrt-x86_64-qt5-imageformats
   ```

2. **Inno Setup 6** — <https://jrsoftware.org/isdl.php> (или
   `winget install JRSoftware.InnoSetup`). Нужен только для установщика: без
   него `package-windows.ps1` соберёт ZIP и выдаст предупреждение.

3. Собрать в PowerShell из папки проекта:

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\build-windows.ps1
   powershell -ExecutionPolicy Bypass -File .\package-windows.ps1
   ```

   Результат появляется в `dist\`.

Скрипты ищут инструменты в таком порядке:

| Что | Переменная окружения | Затем |
|---|---|---|
| MSYS2 UCRT64 | `IMAGE_CONVERTER_QT_ROOT` | `..\Image program\tools\msys64\ucrt64`, `C:\msys64\ucrt64` |
| `ISCC.exe` | `IMAGE_CONVERTER_ISCC` | `..\Image program\tools\inno\ISCC.exe`, `Program Files (x86)\Inno Setup 6`, `%LOCALAPPDATA%\Programs\Inno Setup 6` |

MSYS2 постоянно обновляет пакеты. Проверенная связка: GCC 16.2, Qt 5.15.19,
CMake 4.4.2. `package-windows.ps1` проверяет DLL только на один известный
несовместимый с 1607 вызов, поэтому после обновления MSYS2 сборку стоит
запустить на настоящей Windows 10 1607.
