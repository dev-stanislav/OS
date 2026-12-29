#pragma once
#include "page.h"
#include <quickjs.h>

namespace ripple
{
JSValue canvasCommand(Page&, JSContext*, Element*, Element*, const string&, int, JSValueConst*);
}
