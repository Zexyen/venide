// Armored Core: Verdict Day (Xbox 360).

#include "../../common/src/app.h"
#include "generated/default/acvd_init.h"

struct AcvdApp : VenideApp {
  AcvdApp() : VenideApp("acvd", GetRecompiledModule()) {}
};
REX_TITLE_APP_MAIN(AcvdApp, RunVenide)
