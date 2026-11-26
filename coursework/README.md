# Курсова робота ТРСПО — варіант 24

Програма знаходить прості множники цілого числа методом квадратичного решета. У режимі `--threads 0` блоки просіюються послідовним циклом. Значення від `1` до `20` задають розмір команди OpenMP. Чисельний алгоритм і тестові дані однакові для обох режимів.

## Збирання та запуск на Windows x64

Потрібні CMake 3.20 або новіший, GCC MinGW-w64 із підтримкою C++20 та OpenMP, а також заголовки Boost. Команди перевірено з GCC 16.2.0, Boost 1.88.0 і CMake 4.2.3. Додайте `cmake.exe`, `g++.exe` і `mingw32-make.exe` до `PATH`. Для MinGW використовуйте шлях до репозиторію латиницею.

З кореня репозиторію перейдіть у папку `coursework`. У команді налаштування CMake замініть `C:/deps/boost_1_88_0` на каталог, у якому міститься підпапка `boost`.

```powershell
Set-Location coursework
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release "-DBOOST_INCLUDE_DIR=C:/deps/boost_1_88_0"
cmake --build build
ctest --test-dir build --output-on-failure

.\build\qs.exe 335655090857496232110949 --bound 900 --threads 0
.\build\qs.exe 335655090857496232110949 --bound 900 --threads 12
```

Обидва запуски мають повернути `576815765173*581910396913`. У виводі також є час обчислення, кількість оброблених кандидатів і фактична кількість потоків. `.\build\qs.exe --help` показує параметри програми. Вхідний формат охоплює числа від 2 до 2¹⁰⁰ − 1. Для окремих входів програма може досягти ліміту пошуку чи розміру залишку.

## Демонстраційне вікно

На Windows із .NET Framework 4.8 можна зібрати оболонку Windows Forms. Вона запускає той самий `qs.exe`, тому обидва виконувані файли мають бути в одній папці. Виконайте команди після збирання C++ програми.

```powershell
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
& $csc /nologo /target:winexe /out:build\Demo.exe /r:System.Windows.Forms.dll /r:System.Drawing.dll .\tools\Demo.cs
.\build\Demo.exe
```

## Відтворення експерименту

Потрібен Python 3, а для графіків також Matplotlib. Сценарій перевіряє очікувані множники, фактичний розмір команди та однаковий обсяг роботи. П’ять повторів для трьох чисел і 21 конфігурації дають 315 вимірювань.

```powershell
py .\benchmark.py --exe .\build\qs.exe --repeats 5
py -m pip install matplotlib
py .\tools\plot_results.py
```

Заміряні часи зберігаються в `results/measurements.csv`, середні та метрики — у `results/summary.csv`, графіки — у `figures/`. Вимірювання відображають швидкодію комп’ютера, на якому запущено сценарій.
