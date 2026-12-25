// SoundChip::update() for W parts at a time, included once per instruction
// set by sound_chip.cpp inside a namespace that defines:
//
//   V, W         vector of W 32-bit lanes; masks are 0 or 0xffffffff per lane
//   KFN          attributes of every function here (target instruction set)
//   load, store, set1, add, sub, and_, or_, xor_, eq, sel, lanes, hsum
//   andnot(a, b) ~a & b
//   srl<n>, sll<n>   shifts by a constant
//   gt(a, b)     a > b as signed 32-bit (all values compared here are < 2^31)
//   gather32(table, idx), gather16(table, idx)
//   gather_wave(wave, addr, w0, w1)
//                w0 = exp | delta << 16, w1 = exp_sign | delta_sign << 8
//
// It follows the chip's logic (IC19 envelope, IC9 phase and address, IC8
// sample, gain and exp) step for step, as the scalar code did before: each
// "if" became a mask and a select, so every implementation gives the same
// output bit for bit.

KFN static inline V nz(V a) { return xor_(eq(a, set1(0)), set1(0xffffffffu)); }

KFN static s32 update(SoundChip::Lanes &L, const uint16_t *exp_table,
                      const SoundChip::WaveSample *wave, int *irq_lane)
{
    const V zero = set1(0), one = set1(1);
    const unsigned all_lanes = (1u << W) - 1;
    V acc = zero;
    int irq = -1;

    for (unsigned g = 0; g < SoundChip::NUM_LANES; g += W)
    {
        V env = load(L.env_value + g);
        V dest = load(L.env_dest + g);
        V speed = load(L.env_speed + g);
        V sp7 = and_(speed, set1(0x7f));

        // Parts that are stopped are skipped, for performance: only those
        // whose envelope is also at rest (a part whose envelope just reached
        // 0 must keep raising its end-of-envelope IRQ until the CPU services
        // it, otherwise a lost IRQ leaves the firmware counting the voice as
        // active forever). They keep their envelope and reset their phase.
        V idle = and_(and_(eq(env, zero), eq(dest, zero)), eq(sp7, zero));
        if (lanes(idle) == all_lanes)
        {
            store(L.sub_phase + g, zero);
            continue;
        }
        V phase = load(L.sub_phase + g);
        V f0 = load(L.flags_0_mask + g);
        V f1 = load(L.flags_1_mask + g);

        // IC19: envelope
        V some_high = nz(sp7);
        V inv = nz(and_(speed, set1(0x80)));
        V a = sel(f0, env, set1(1u << 25));
        V ci = and_(some_high, inv);
        V b = or_(gather32(env_table, speed), and_(ci, set1(0x7fu << 21)));

        V a3 = add(add(one, srl<20>(a)), load(L.env_offset + g));
        V of3 = gt(a3, set1(0xff));
        a3 = and_(a3, set1(0xff));
        V volume = or_(and_(f0, and_(srl<14>(a), set1(0x3f))),
                       or_(sll<6>(and_(a3, set1(0xf))),
                           and_(of3, sll<6>(and_(a3, set1(0xf0))))));
        volume = andnot(volume, set1(0x3fff));

        V o1 = add(add(a, b), and_(ci, one));
        V of1 = gt(o1, set1(0xfffffff));
        o1 = and_(o1, set1(0xfffffff));
        V o2 = add(add(srl<20>(o1), andnot(dest, set1(0xff))), one);
        V of2 = gt(o2, set1(0xff));
        V end = and_(some_high, or_(xor_(of1, inv), xor_(inv, of2)));
        V new_env = sel(end, sll<20>(dest), o1);

        // IC9: phase, loop, wave address
        V ad1 = and_(add(load(L.phase_inc + g), phase), set1(0xffffff));
        V ad2 = add(add(one, srl<16>(ad1)), andnot(load(L.wave_addr_loop + g), set1(0xff)));
        V co = gt(ad2, set1(0xff));
        ad2 = and_(ad2, set1(0xff));
        V high = sel(co, ad2, srl<16>(ad1));
        V new_sub = and_(f1, or_(and_(ad1, set1(0xffff)), sll<16>(high)));
        // (the wave ROMs hold 0x20000 samples: garbage voice data must not
        // read past them)
        V addr = and_(or_(sll<11>(load(L.wave_addr_high + g)), and_(srl<9>(new_sub), set1(0x7ff))),
                      set1(0x1ffff));
        V sel_sample_type = or_(nz(and_(addr, set1(0x1c000))),
                                and_(nz(and_(addr, set1(0x2000))), nz(and_(addr, set1(0x1800)))));
        V phase_hi = or_(or_(load(L.pitch_hi_mask + g), nz(and_(new_sub, set1(0xf00000)))),
                         xor_(f1, set1(0xffffffffu)));

        // IC8: sample, log-domain gain, exp
        V w0, w1;
        gather_wave(wave, addr, w0, w1);
        V pa = or_(and_(w0, set1(0xffff)), and_(sel_sample_type, one));
        V pb = or_(srl<16>(w0), andnot(sel_sample_type, one));
        volume = or_(volume, and_(phase_hi, set1(0xfu << 10)));

        V t1 = add(volume, pa);
        t1 = or_(and_(t1, set1(0x3fff)), and_(gt(t1, set1(0x3fff)), set1(0x3c00)));
        V a3b = add(gather32(addr_table, and_(srl<5>(new_sub), set1(0xf))), and_(pb, set1(0x1ff)));
        a3b = or_(and_(a3b, set1(0x1ff)), and_(gt(a3b, set1(0x1ff)), set1(0x1e0)));
        V t2 = add(volume, sll<5>(a3b));
        t2 = or_(and_(t2, set1(0x3fff)), and_(gt(t2, set1(0x3fff)), set1(0x3c00)));

        V sign_pa = and_(w1, one), sign_pb = and_(srl<8>(w1), one);
        V e1 = sub(gather16(exp_table, or_(sll<14>(sign_pa), t1)), sll<15>(sign_pa));
        V e2 = sub(gather16(exp_table, or_(sll<14>(sign_pb), t2)), sll<15>(sign_pb));

        // (parts whose envelope is 0 are not heard: a hack against voices
        // ringing, still to be investigated)
        V heard = andnot(idle, nz(new_env));
        acc = add(acc, and_(add(e1, e2), heard));

        store(L.env_value + g, sel(idle, env, new_env));
        store(L.sub_phase + g, andnot(idle, new_sub));

        if (irq < 0)
        {
            unsigned m = lanes(andnot(idle, end));
            if (m)
            {
                unsigned lane = 0;
                while (!((m >> lane) & 1))
                    lane++;
                irq = (int)(g + lane);
            }
        }
    }

    *irq_lane = irq;
    return hsum(acc);
}
