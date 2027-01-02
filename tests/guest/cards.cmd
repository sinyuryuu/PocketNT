@echo off
rem The drive of a card (--drive): in the list while the folder that it stands for is there. "ren" stands for the hand that takes it out.
setlocal
set /p at=<C:\t\cards.txt
set at=Z:%at:/=\%
call :list
echo on the card>F:\one.txt
md F:\folder
copy F:\one.txt F:\folder\two.txt >nul
type F:\folder\two.txt
type %at%\card\one.txt
vol F: | find "Card" >nul && echo its label
ren %at%\card card.out
call :list
type F:\one.txt >nul 2>nul || echo nothing to read
ren %at%\card.out card
call :list
type F:\one.txt
move F:\one.txt C:\t\cards.tmp >nul && type C:\t\cards.tmp
del C:\t\cards.tmp
dir /b F:\
rem One that nobody knew when Windows started (--card): the app puts a link to its folder there.
call :stick
ren %at%\cardG\label.new label
ren %at%\cardG\at.new at
call :stick
vol G: | find "Stick" >nul && echo its label
echo on the stick>G:\one.txt
md G:\folder
copy G:\one.txt G:\folder\two.txt >nul
type %at%\stick\folder\two.txt
pushd G:\folder && (dir /b & popd)
for %%f in (G:\ G:\folder) do echo %%f %%~af
copy G:\folder\two.txt C:\t\cards.tmp >nul && type C:\t\cards.tmp
del C:\t\cards.tmp
ren %at%\stick stick.out
call :stick
ren %at%\stick.out stick
exit /b 0
:stick
fsutil fsinfo drives | find "G:\" >nul && (echo G: is there) || echo no G:
exit /b 0
:list
fsutil fsinfo drives | find "F:\" >nul && (echo F: is there) || echo no F:
exit /b 0
