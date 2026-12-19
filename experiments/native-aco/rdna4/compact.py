"""Build the E11a guarded 4K route in an isolated source copy."""
RESOURCES={
    '783-omit1':(784,'FEATURE_PAIR','feature-pair'),
    '758-omit1':(785,'TAIL_PAIR','tail-pair'),
    '736-omit1':(786,'COMPOSE_PAIR','compose-pair'),
}


def overlay(source,specialized=False):
    def change(name,old,new):
        path=source/'src'/name
        text=path.read_text(encoding='utf-8')
        if text.count(old)!=1:
            raise ValueError((name,old,text.count(old)))
        path.write_text(text.replace(old,new),encoding='utf-8')
    def edit(old,new):
        change('NetworkPort.cpp',old,new)
    for label,(rid,macro,name) in RESOURCES.items():
        for file,line in [('NativeAcoImageIds.h',f'#define ID_ACO_{macro} {rid}'),
                          ('NativeAco.rc',f'ID_ACO_{macro} RCDATA "../experiments/native-aco/elf/{name}.elf"')]:
            with (source/'src'/file).open('a') as f:
                f.write('\n'+line+'\n')
    change('DirectOutput.h','bool fuseTail = false;','bool fuseTail = false;\n\t\tbool pairProjection = false;')
    change('FrameGenerator.cpp','direct.fuseTail = fuseTail;','''direct.fuseTail = fuseTail;
	direct.pairProjection = fuseTail && uhd && !navi31 && frameCount == 3 && timedShare && time == 0.0f &&
		inverted && tenBit && rw == 2560 && rh == 1440 && prevSize.x == rw && prevSize.y == rh;''')
    edit('UINT markedWidth = 0;', '''bool pairProjection = false;
		UINT markedWidth = 0;''')
    edit('NativeAco::Pipeline tailCompose, tailCompose1440;', '''NativeAco::Pipeline tailCompose, tailCompose1440;
		NativeAco::Pipeline pairFeature, pairTail, pairCompose;
		bool triedPair = false;''')
    edit('r.markedWidth = 0;', 'r.pairProjection = false;\n\t\t\tr.markedWidth = 0;')
    edit('auto& pipe = qhd ? CurrentPort().tailCompose1440 : CurrentPort().tailCompose;',
         '''auto& pipe = r.pairProjection ? CurrentPort().pairTail :
			qhd ? CurrentPort().tailCompose1440 : CurrentPort().tailCompose;
		if (r.pairProjection && (!pipe.pso || qhd)) return false;''')
    edit('r.diagTailReason = qhd ? "fused-759-plain"', '''r.diagTailReason = r.pairProjection ? "fused-785-pair" :
			qhd ? "fused-759-plain"''')
    # The old 783 and 736 PSOs are left intact. Do not omit D unless both
    # possible consumers have already been imported, including the split one.
    key='auto& pipeline = fullFrame ? port.fullFrameFeature'
    edit(key,'''if (fullFrame && fusionScope && fusionScope->pairProjection && r.plainTailWidth == 3840 &&
			r.shader->sdkElf == ID_ACO_FEATURE && (*featureConstants)[48] == 0)
		{
			if (!std::exchange(port.triedPair, true))
			{
				ComPtr<ID3D12Device> device;
				if (SUCCEEDED(r.list->GetDevice(IID_PPV_ARGS(&device))) && Prepare(device.Get()))
				{
					port.pairCompose = NativeAco::Import(device.Get(), 0, ID_ACO_COMPOSE_PAIR, 8, 8);
					port.pairTail = NativeAco::Import(device.Get(), ID_ACO_TAIL_COMPOSE_ROOT, ID_ACO_TAIL_PAIR, 128, 1);
					port.pairFeature = NativeAco::Import(device.Get(), 0, ID_ACO_FEATURE_PAIR, 16, 8);
				}
			}
			r.pairProjection = port.pairCompose.pso && port.pairTail.pso && port.pairTail.root && port.pairFeature.pso;
		}
		auto& pipeline = r.pairProjection && fullFrame ? port.pairFeature.pso :
			r.pairProjection && id == ID_ACO_COMPOSE ? port.pairCompose.pso :
			fullFrame ? port.fullFrameFeature''')
    if specialized:
        edit('r.shader->sdkElf == ID_ACO_FEATURE && (*featureConstants)[48] == 0)', '''r.shader->sdkElf == ID_ACO_FEATURE && (*featureConstants)[48] == 0 &&
			!(*featureConstants)[0] && !(*featureConstants)[1] && !(*featureConstants)[4] && !(*featureConstants)[5] &&
			!(*featureConstants)[34] && !(*featureConstants)[35] &&
			(*featureConstants)[12] == 2560 && (*featureConstants)[13] == 1440 &&
			(*featureConstants)[16] == 2560 && (*featureConstants)[17] == 1440)''')
