#pragma once
#include <minikit/minikit.h>
#include <wincompat/programs.h>

namespace winexe
{
using std::string;
using std::vector;
using namespace mk;

void launch(const string& path);
void browse(Window* host);
void showLibrary();
void showInstalled();
void review(wincompat::Package package, string error);
void showInfo(Window* host);
}
