// Armored Core V (Xbox 360).

#include "../../common/src/app.h"
#include "generated/default/acv_init.h"

struct AcvApp : VenideApp {
  AcvApp() : VenideApp("acv", GetRecompiledModule()) {}
};
REX_TITLE_APP_MAIN(AcvApp, RunVenide)
