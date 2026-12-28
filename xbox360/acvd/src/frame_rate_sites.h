// Found by comparing the code with Armored Core V. No match was found for the recoil of the AC, its
// smoothed movement, its change of speed and three countdowns.
REX_MIDASM_AT(PresentMode, 0x82E16534, after, r28);
REX_MIDASM_AT(PresentMode, 0x82E1658C, after, r30);
REX_MIDASM_AT(FrameLimit, 0x82B22874, before, f27);
REX_MIDASM_AT(FrameTime, 0x82B22790, before, f1);
REX_MIDASM_AT(Decay, 0x825C9314, after, f13);  // A menu animation.
REX_MIDASM_AT(Decay, 0x82C38AFC, after, f0);   // The turn of a marker to its target.
REX_MIDASM_AT(Decay, 0x828592C0, after, f0);   // The lean of the AC, old part. See Blend.
REX_MIDASM_AT(Decay, 0x8288B46C, after, f0);   // The charge of a weapon that is let go.
REX_MIDASM_AT(Decay, 0x82BFF454, after, f3);   // The camera shake.
REX_MIDASM_AT(Blend, 0x824E1A00, after, f31);  // A menu cursor.
REX_MIDASM_AT(Blend, 0x825F6100, after, f0);   // The lines of a HUD graph.
REX_MIDASM_AT(Blend, 0x826A84A8, after, f13);  // The size of a menu item.
REX_MIDASM_AT(Blend, 0x8282D71C, after, f0);   // The loss of speed above the limit.
REX_MIDASM_AT(Blend, 0x8283A7D0, after, f0);   // A flash. See FlashShrink.
REX_MIDASM_AT(Blend, 0x828592C8, after, f0);   // The lean of the AC, new part.
REX_MIDASM_AT(Blend, 0x82C4781C, after, f11);  // The height of the feet.
REX_MIDASM_AT(Blend, 0x82C00194, after, f0);   // The height of the camera.
REX_MIDASM_AT(PerFrame, 0x825299C8, after, f0);   // Long texts that scroll, such as the credits: up
REX_MIDASM_AT(PerFrame, 0x82529AF4, after, f0);   // and down.
REX_MIDASM_AT(PerFrame, 0x8258ACD8, after, f28);  // The AC in the garage, turned with the stick.
REX_MIDASM_AT(PerFrame, 0x8258C0D8, after, f13);  // The camera of the garage.
REX_MIDASM_AT(PerFrame, 0x8264A690, after, f0);   // The movement of a HUD layer.
REX_MIDASM_AT(PerFrame, 0x82890DDC, after, f0);   // The turn of an effect.
REX_MIDASM_AT(PerFrame, 0x828AD588, after, f13);  // The time that hit targets stay on a list.
REX_MIDASM_AT(PerFrame, 0x82C46DDC, after, f0);   // The lean of the AC in a turn.
REX_MIDASM_AT(PerFrame, 0x82BFF420, after, f13);  // The camera shake, one line per axis.
REX_MIDASM_AT(PerFrame, 0x82BFF430, after, f10);
REX_MIDASM_AT(PerFrame, 0x82BFF440, after, f7);
REX_MIDASM_AT(WholeAmount, 0x824C9BEC, after, f0);  // Three things in menus that blink.
REX_MIDASM_AT(WholeAmount, 0x8254B268, after, f0);
REX_MIDASM_AT(WholeAmount, 0x8254B2BC, after, f0);
REX_MIDASM_AT(WholeAmount, 0x8263191C, after, f0);
REX_MIDASM_AT(WholeAmount, 0x8272075C, after, f11);  // A decal that is moved with the stick
REX_MIDASM_AT(WholeAmount, 0x82720754, after, f0);   // and turned.
REX_MIDASM_AT(WholeAmount, 0x8288B760, before, f1);  // What a weapon has left. It warns at 50, 30 and 10%.
REX_MIDASM_AT(SoundSpeed, 0x8289F794, after, f12);
REX_MIDASM_AT(FlashShrink, 0x8283A7D8, after, f13);
REX_MIDASM_AT(MenuRepeat, 0x82B8830C, after, r10);
REX_MIDASM_AT(MenuRepeat, 0x82B88328, after, r10);
REX_MIDASM_AT(MenuRepeat, 0x82B88374, after, r10);
REX_MIDASM_AT(MenuRepeat, 0x82B88390, after, r10);
REX_MIDASM_AT(LastFrames, 0x82BB9B60, after, r11);
REX_MIDASM_AT(Countdown, 0x82831018, after, r11);
REX_MIDASM_AT(Countdown, 0x828C4584, after, r11);
REX_MIDASM_AT(Countdown, 0x828D870C, after, r11);  // An enemy decides again.
REX_MIDASM_AT(Countdown, 0x828E1FEC, after, r11);
REX_MIDASM_AT(Countdown, 0x82A9D478, after, r11);  // The search for a path.
REX_MIDASM_AT(CountUp, 0x82BC613C, after, r11);
REX_MIDASM_AT(FireInterval, 0x829E18A0, after, f0);  // After the last shot of a burst.
REX_MIDASM_AT(FireInterval, 0x829E18B0, after, f0);  // In a burst.
REX_MIDASM_AT(FireProgress, 0x829E193C, after, f1);
