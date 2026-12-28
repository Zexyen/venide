REX_MIDASM_AT(CameraAspect, 0x82303F1C, after, f8);
REX_MIDASM_AT(CameraAspect, 0x82304CF8, after, f5);
REX_MIDASM_AT(CameraAspect, 0x82BE5040, before, f2);  // 3D parts of the HUD and menus.
REX_MIDASM_AT(FlatRange, 0x82BE5380, before, f1, f2);
REX_MIDASM_AT(MenuScale, 0x8243DDB8, before, f6);
REX_MIDASM_AT(MenuMiddle, 0x8243DDBC, before, f6);
REX_MIDASM_AT(MarkerPlace, 0x829384B4, after, f7);
REX_MIDASM_AT(MenuCover, 0x8249B820, before, r4);  // FrontFilterDialog::SetVisible.
REX_MIDASM_AT(MissionDraw, 0x8274DAB8, before);    // IngameWorldImpl::Draw, after null world check.
REX_MIDASM_AT(FrameBegin, 0x82B120F0, before);
REX_MIDASM_AT(FramePresent, 0x82CA6490, before);
REX_MIDASM_AT(FramePresent, 0x82CA64E8, before);
