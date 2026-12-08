@echo off
call setenv
if "%1"=="VS2010" goto VS2010
%RS_TOOLSRUBY% %RS_TOOLSROOT%\script\coding\projbuild\helper.rb --project=network --in_format=rageprojbuilder --unity_build_enabled type=project template=%RS_TOOLSROOT%\etc\projbuild\tester_2005
if "%1"=="VS2008" goto END
:VS2010
call %RS_TOOLSROOT%\script\util\projgen\rebuildGameLibrary.bat network.txt %2 %3
:END