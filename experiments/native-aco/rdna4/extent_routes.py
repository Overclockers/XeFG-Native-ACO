"""Build independent, fail-closed 508 tail routes on the E45d control."""
from pathlib import Path


def overlay(source, enabled):
    def edit(file, old, new):
        path=source/'src'/file
        text=path.read_text(encoding='utf-8')
        if text.count(old)!=1:
            raise ValueError((file,old))
        path.write_text(text.replace(old,new),encoding='utf-8')
    def port(old,new):
        edit('NetworkPort.cpp',old,new)

    table={1920:(1080,1280,720,787,'759-1080'),3440:(1440,2293,960,788,'759-ultra')}
    if not enabled or not set(enabled)<=table.keys() or len(set(enabled))!=len(enabled):
        raise ValueError(enabled)
    resources={}
    rows=[]
    for w in sorted(enabled):
        h,rw,rh,slot,label=table[w]
        macro=f'ID_ACO_TAIL_COMPOSE_W{w}'
        name=f'tail-compose-w{w}'
        for file,line in [('NativeAcoImageIds.h',f'#define {macro} {slot}'),
                          ('NativeAco.rc',f'{macro} RCDATA "../experiments/native-aco/elf/{name}.elf"')]:
            with (source/'src'/file).open('a') as f:
                f.write(line+'\n')
        rows.append(f'\t\t{{ {w}, {h}, {rw}, {rh}, {macro}, "fused-{slot}-plain" }},')
        resources[label]=(slot,macro,name)
    edit('DirectOutput.h','bool pairProjection = false;', '''bool pairProjection = false;
		UINT cellTailWidth = 0;''')
    cond=' ||\n\t\t '.join(f'(w == {w} && h == {table[w][0]} && rw == {table[w][1]} && rh == {table[w][2]})'
                                for w in sorted(enabled))
    edit('FrameGenerator.cpp','const bool fuseTail = (navi31 ?', '''const bool cellTail = !navi31 && frameCount == 3 && timedShare && time == 0.0f &&
		inverted && tenBit && prevSize.x == rw && prevSize.y == rh &&
		('''+cond+''');
	const bool fuseTail = (navi31 ?''')
    edit('FrameGenerator.cpp','(uhd || qhdTail) && useOutputHooks','(uhd || qhdTail || cellTail) && useOutputHooks')
    edit('FrameGenerator.cpp','direct.fuseTail = fuseTail;', '''direct.fuseTail = fuseTail;
	direct.cellTailWidth = fuseTail && cellTail ? w : 0;''')

    key='struct PendingTail\n\t{'
    port(key,'''struct CellTail
	{
		UINT width, height, renderWidth, renderHeight;
		WORD resource;
		const char* reason;
	};
	constexpr CellTail cellTails[] = {
'''+'\n'.join(rows)+'''
	};

	struct PendingTail
	{
		UINT columns = 32;
		const CellTail* cell = nullptr;''')
    port('NativeAco::Pipeline pairFeature, pairTail, pairCompose;', '''NativeAco::Pipeline pairFeature, pairTail, pairCompose;
		NativeAco::Pipeline cellCompose[std::size(cellTails)];''')
    port('const bool compatibleTail =','''const CellTail* cell = nullptr;
					if (scope && scope->cellTailWidth && !NativeAco::ReducedSet() && tail.resource == 508 && columns == 16)
						for (const auto& spec : cellTails)
							if (scope->cellTailWidth == spec.width && r.plainTailWidth == spec.width &&
								W * 2 == spec.width && H * 2 == spec.height)
								cell = &spec;
					const bool compatibleTail =''')
    port('r.activeHeap && compatibleTail && !audit &&\n\t\t\t\t\t\t(tail.resource == 680 || qhdTail) && columns == 32 && rows == 16)',
         '''r.activeHeap && !audit && rows == 16 &&
						(cell || (compatibleTail && (tail.resource == 680 || qhdTail) && columns == 32)))''')
    port('pending.pso = tail.pso.Get();','''pending.pso = tail.pso.Get();
						pending.columns = columns;
						pending.cell = cell;''')
    port('(t.words[0] + 31) / 32','(t.words[0] + t.columns - 1) / t.columns')
    port('if (qhd && GetEnvironmentVariableW','if ((qhd || t.cell) && GetEnvironmentVariableW')
    port('auto& pipe = r.pairProjection ?', '''auto& pipe = t.cell ? CurrentPort().cellCompose[t.cell - cellTails] :
			r.pairProjection ?''')
    port('qhd ? ID_ACO_TAIL_COMPOSE_1440 : ID_ACO_TAIL_COMPOSE, 128, 1);',
         't.cell ? t.cell->resource : qhd ? ID_ACO_TAIL_COMPOSE_1440 : ID_ACO_TAIL_COMPOSE, 128, 1);')
    port('r.diagTailReason = r.pairProjection ?', 'r.diagTailReason = t.cell ? t.cell->reason : r.pairProjection ?')
    port('// Both specializations cover 16x8 half-resolution texels per group.',
         '// Edge workgroups clip all image stores to the exact half-resolution extent.')
    port('t.words[0] / 16, t.words[1] / 8','(t.words[0] + 15) / 16, (t.words[1] + 7) / 8')
    port('const UINT fullHeight = fullWidth == 2560 ? 1440 : 2160;',
         'const UINT fullHeight = plain && r.tail.cell ? r.tail.cell->height : fullWidth == 2560 ? 1440 : 2160;')
    port('!NativeAco::ReducedSet() && fullWidth != 2560','!NativeAco::ReducedSet() && fullWidth == 3840')
    key='const bool fullGeometry = fullOutput'
    port(key,'''const auto* activeScope = DirectOutput::Scope::current;
			if (activeScope && activeScope->cellTailWidth && r.nativeImages && r.shader->sdkElf == ID_ACO_FEATURE &&
				r.colorMark == NetworkPort::ColorMark::WithCamera && c.size() == 51 && alignedBase &&
				!c[0] && !c[1] && !c[4] && !c[5] && !c[48])
			{
				for (const auto& spec : cellTails)
				{
					const UINT w = spec.width, h = spec.height;
					if (activeScope->cellTailWidth == w && x == (w + 15) / 16 && y == (h + 31) / 32 &&
						c[8] == w && c[9] == h && c[12] == spec.renderWidth && c[13] == spec.renderHeight &&
						c[16] == spec.renderWidth && c[17] == spec.renderHeight &&
						c[28] == w / 2 && c[29] == h / 2 && c[30] >= w / 2 && c[31] >= h / 2 &&
						c[36] == w / 4 && c[37] == ((h / 4 + 3) & ~3u) && c[38] == w && c[39] == h && c[46] >= w / 4)
						r.plainTailWidth = w;
				}
			}
			'''+key)
    return resources
