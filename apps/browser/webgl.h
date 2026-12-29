#pragma once
#include "page.h"
#include <quickjs.h>

namespace ripple
{
bool graphicsAvailable();
JSValue webGLCommand(Page&, JSContext*, Element*, const string&, JSValueConst, JSValueConst);
}
