"""Offline compilation of the dedicated Network port kernel sources."""
import argparse
import json
import shutil
from pathlib import Path
from pal import HERE, exporter, package

def build(base, mesa_dir, publish):
    compiler = mesa_dir/"tools"
    directory = mesa_dir/"dedicated"
    directory.mkdir(exist_ok=True)
    exporter(compiler,directory)
    manifest = {}
    variants = [
        ("tail-rows","tail_rows.comp",[0,1,4],[],16),
        ("tail-chain", "tail_chain.comp", [0,1,4], [], 20),
        ("win-weights","win_weights.comp",[0],[],4),
        ("win-image","win_pool.comp",[0,1],["-DIMAGE=1","-DCOUT=16"],32),
        ("win-buffer","win_pool.comp",[0],["-DCOUT=32"],32),
        ("head-int","refine_output.comp",[0,1,2,4],[],64),
        ("head-half","refine_output.comp",[0,1,2,4],["-DHALF=1"],64),
        ("audit-sdk", "audit_sdk.comp", [0,4], [], 12),
        ("coarse-window", "input_window.comp", [0,1], [], 64),
        ("refine-window", "input_window.comp", [0,1,2], ["-DREFINE=1"], 64),
        ("coarse-reduce", "head_reduce.comp", [0,4], [], 64),
        ("refine-reduce", "head_reduce.comp", [0,1,2,4], ["-DREFINE=1"], 64),
        ("flow-cells", "flow_cells.comp", [1,2,4], [], 52),
        ("clear-splat-view", "clear_splat_view.comp", [4], [], 0),
        ("pool-image", "pool_quad.comp", [0, 1], [], 24),
        ("pool-buffer", "pool_quad.comp", [0], ["-DFROM_BUFFER=1"], 24),
        ("tail-cells", "tail_cells.comp", [0,1,4], [], 16),
        ("flow-patch", "flow_patch.comp", [0], [], 28),
        ("coarse-down", "flow_patch.comp", [0], ["-DINPUT_BLOCKS=7", "-DSTRIDE=2"], 44),
        ("refine-down", "flow_patch.comp", [0], ["-DINPUT_BLOCKS=2", "-DOUTPUT_BLOCKS=4", "-DSTRIDE=2"], 44),
        ("refine-patch", "flow_patch.comp", [0], ["-DINPUT_BLOCKS=4", "-DOUTPUT_BLOCKS=4"], 28),
    ]
    variants.append(("coarse-column-patch","flow_patch.comp",[0],["-DCOLUMN_PATCH=1"],28))
    variants.append(("coarse-scatter","flow_patch.comp",[0],["-DCOLUMN_PATCH=1","-DSCATTER_INPUT=1"],28))
    for axis,defines in (("x",[]),("y",["-DVERTICAL=1"])):
        variants.append(("coarse-twins-"+axis,"coarse_twins.comp",[0],defines,28))
    for rows in (1,2):
        variants.append((f"image-window-{rows}","image_pool_window.comp",[0,1],[f"-DOUTPUT_ROWS={rows}"],32))
    for name,extra in (("direct",[]),("separable",["-DHORIZONTAL_PASS=1"])):
        variants.append(("tail-"+name,"tail_low_tile.comp",[0,1,4],["-DCACHE_COLUMNS=32","-DPIXEL_WINDOW=1",*extra],16))
    variants.append(("tail-column","tail_low_tile.comp",[0,1,4],["-DCACHE_COLUMNS=32","-DCOLUMN_LOAD=1"],16))
    for name,extra in (("pair-16",["-DPAIR_OUTPUT=1"]),("pair-8",["-DPAIR_OUTPUT=1","-DTILE_HEIGHT=8"]),
                       ("tile-8",["-DTILE_HEIGHT=8"])):
        variants.append(("tail-"+name,"tail_low_tile.comp",[0,1,4],["-DCACHE_COLUMNS=32","-DCOLUMN_LOAD=1",*extra],16))
    for rows in (8,4,2):
        variants.append((f"tail-strip-{rows}","tail_strips.comp",[0,1,4],
                         ["-DCACHE_COLUMNS=32","-DCOLUMN_LOAD=1","-DPIXEL_WINDOW=1",f"-DSTRIP_ROWS={rows}"],16))
    for cols in (16,32):
        variants.append((f"tail-matrix-{cols}","tail_matrix_cells.comp",[0,1,4],[f"-DCACHE_COLUMNS={cols}"],16))
        variants.append((f"tail-low-{cols}","tail_low_tile.comp",[0,1,4],[f"-DCACHE_COLUMNS={cols}"],16))
    for i,cin,cout,step,lower in ((2,32,64,2,0),(3,64,128,2,0),(4,128,64,1,0),
                                  (5,64,64,1,0),(6,64,32,1,-128),(7,32,32,1,0),
                                  (8,32,16,1,-128),(9,16,16,1,0),(10,16,16,1,-128)):
        defines=[f"-DCIN={cin}",f"-DCOUT={cout}",f"-DSTEP={step}",f"-DLOWER={lower}"]
        up=i in (5,7,9)
        if up: defines.append("-DUPSAMPLE=1")
        variants.append((f"unet-patch-{i}","unet_patch.comp",[0],defines,48 if up else 32))
    for name,cin,cout,flow,lower in [
        ("coarse",224,224,True,-128),("refine",64,64,True,-128),("unet-4",128,64,False,0),
        ("unet-6",64,32,False,-128),("unet-8",32,16,False,-128),("unet-10",16,16,False,-128)]:
        defines=[f"-DCIN={cin}",f"-DCOUT={cout}",f"-DLOWER={lower}","-DROWS=4"]
        if flow: defines.append("-DFLOW=1")
        variants.append(("stripe-"+name,"stripe_conv.comp",[0],defines,28 if flow else 32))
        if name!="refine":
            variants.append(("column-"+name,"stripe_conv.comp",[0],[*defines,"-DCOLUMN_LOAD=1"],28 if flow else 32))
    variants.append(("decode5-up","decode5_up.comp",[0],[],40))
    variants.append(("decode5-conv","stripe_conv.comp",[0],["-DCIN=64","-DCOUT=64","-DLOWER=0","-DROWS=4"],32))
    for layer,channels in ((5,64),(7,32),(9,16)):
        variants.append((f"decoder-packed-{layer}","decoder_cells.comp",[0],[f"-DCHANNELS={channels}","-DPACKED_INPUT=1"],48))
        variants.append((f"decoder-cells-{layer}","decoder_cells.comp",[0],[f"-DCHANNELS={channels}"],48))
    for name,cin,cout,step,split in [
        ("coarse-down",112,224,2,2),("coarse",224,224,1,4),("refine-down",32,64,2,2),("refine",64,64,1,2)]:
        defines=[f"-DCIN={cin}",f"-DCOUT={cout}","-DROWS=2","-DFLOW=1",f"-DSTEP={step}",f"-DSPLIT={split}"]
        variants.append(("split-"+name,"stripe_conv.comp",[0],defines,44 if step==2 else 28))
    for layer,cin,cout in ((0,16,16),(1,16,32),(2,32,64),(3,64,128)):
        defines=[f"-DCIN={cin}",f"-DCOUT={cout}"]
        if layer==0:defines.append("-DIMAGE=1")
        variants.append((f"pool-stripe-{layer}","pool_stripe.comp",[0,1] if layer==0 else [0],defines,32))
    for layer,cin,cout in ((2,32,64),(3,64,128)):
        variants.append((f"pool-pairs-{layer}","pool_pairs.comp",[0],[f"-DCIN={cin}",f"-DCOUT={cout}"],32))
    for name,cin,cout,step,pack in [
        ("coarse-down",112,224,2,2),("coarse",224,224,1,2),("refine-down",32,64,2,4),("refine",64,64,1,4)]:
        defines=[f"-DCIN={cin}",f"-DCOUT={cout}",f"-DSTEP={step}",f"-DPACK={pack}","-DROWS=1"]
        variants.append(("channel-"+name,"channel_conv.comp",[0],defines,44 if step==2 else 28))
    # End-to-end layouts share the weights and the SDK-facing input/output format.
    for layout,name in ((1,"row"),(2,"tile")):
        for base_name in ("refine-window","channel-refine-down","channel-refine","head-int"):
            original=next(v for v in variants if v[0]==base_name)
            _,source,tables,defines,push=original
            variants.append((name+"-"+base_name,source,tables,[*defines,f"-DREFINE_LAYOUT={layout}"],push))
    for name,extra in (("refine-fused-int",[]),("refine-fused-half",["-DHALF_HEAD=1"])):
        variants.append((name,"channel_conv.comp",[0,1,2,4],
                         ["-DCIN=64","-DCOUT=64","-DSTEP=1","-DPACK=4","-DROWS=1","-DFUSE_HEAD=1",*extra],52))
        _,source,sets,defines,push=variants[-1]
        variants.append(("row-"+name,source,sets,[*defines,"-DREFINE_LAYOUT=1"],push))
    for pack in (2,4):
        for layout in ("planar","row"):
            defines=[f"-DPACK={pack}"]
            if layout=="row":defines.append("-DREFINE_LAYOUT=1")
            variants.append((f"double-refine-{pack}-{layout}","double_refine.comp",[0],defines,28))
    for kind in range(10,18):
        tables=[0,2,3] if kind in (12,17) else [0,2]
        variants.append((f"weights-{kind}","weight_tiles.comp",tables,[f"-DKIND={kind}"],16))
    for label,flag in (("columns","-DCOLUMN_LOAD=1"),("bytes","-DUNPACK_BYTES=1")):
        for layout,original in (("planar","channel-refine"),("row","double-refine-2-row")):
            _,source,tables,defines,push=next(v for v in variants if v[0]==original)
            variants.append((f"refine-{label}-{layout}",source,tables,[*defines,flag],push))
    for layer in (0,1,2,3,5,7,9):
        source_name=(f"pool-stripe-{layer}" if layer<2 else f"pool-pairs-{layer}" if layer<4 else f"decoder-cells-{layer}")
        _,source,tables,defines,push=next(v for v in variants if v[0]==source_name)
        variants.append((f"column-window-{layer}",source,tables,[*defines,"-DCOLUMN_LOAD=1"],push))
    for layer in range(4):
        _,source,tables,defines,push=next(v for v in variants if v[0]==f"column-window-{layer}")
        variants.append((f"pool-parity-{layer}",source,tables,[*defines,"-DPARITY_LDS=1"],push))
        if layer:
            variants.append((f"pool-direct-{layer}",source,tables,[*defines,"-DDIRECT_BUFFER=1"],push))
    for name,extra in (("shift",[]),("padded",["-DPADDED_READS=1"])):
        for layer,original in ((5,"column-window-5"),(7,"column-window-7"),(9,"column-window-9"),(11,"tail-column")):
            _,source,tables,defines,push=next(v for v in variants if v[0]==original)
            label=f"tail-{name}" if layer==11 else f"decoder-{name}-{layer}"
            variants.append((label,source,tables,[*defines,"-DBLEND_SHIFT=1",*extra],push))
    variants.append(("tail-interior","tail_low_tile.comp",[0,1,4],
                     ["-DCACHE_COLUMNS=32","-DCOLUMN_LOAD=1","-DBLEND_SHIFT=1","-DPADDED_READS=1","-DINTERIOR_TILES=1"],16))
    _,source,tables,defines,push=next(v for v in variants if v[0]=="tail-padded")
    variants.append(("tail-reuse-rows",source,tables,[*defines,"-DREUSE_INPUT_ROWS=1"],push))
    for name, filename, tables, defines, push in variants:
        source = HERE/"kernels"/filename
        types = [2,0,0,3] if name.startswith("tail-") else [2,0,0,0]
        if name in ("clear-splat-view","flow-cells","audit-sdk","refine-window","coarse-reduce","refine-reduce","head-int","head-half"): types=[0,0,0,0]
        if name.endswith(("-refine-window","-head-int")):types=[0,0,0,0]
        if "refine-fused-" in name:types=[0,0,0,0]
        dims=[64,1,1] if filename in ("weight_tiles.comp","audit_sdk.comp","win_weights.comp") else [128,1,1]
        elf = package(compiler,directory,name,tables,types,dims,push,base,source,defines)
        artifact = HERE/"elf"/elf.name
        result = json.loads(elf.with_name(name+"-manifest.json").read_text())
        result.update(source=str(source.relative_to(HERE)),defines=defines)
        if any(d.startswith("-DREFINE_LAYOUT=") for d in defines):
            from mesa import sha
            header=HERE/"kernels/refine_layout.glsl"
            result["includes"]={str(header.relative_to(HERE)):sha(header.read_bytes().replace(b"\r\n", b"\n"))}
        if "-DPIXEL_WINDOW=1" in defines:
            from mesa import sha
            header=HERE/"kernels/tail_pixels.glsl"
            result["includes"]={str(header.relative_to(HERE)):sha(header.read_bytes().replace(b"\r\n", b"\n"))}
        manifest[name] = result
        if publish:
            artifact.parent.mkdir(exist_ok=True)
            shutil.copyfile(elf,artifact)
        elif elf.read_bytes()!=artifact.read_bytes():
            raise ValueError("ELF reproduction mismatch: "+name)
    if publish:
        (HERE/"elf/manifest.json").write_text(json.dumps(manifest,indent=2)+"\n")

if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base",type=Path,default=Path("/opt/xefg/26.3.1"))
    parser.add_argument("--build-dir",type=Path)
    parser.add_argument("--publish",action="store_true")
    args=parser.parse_args()
    build(args.base,args.build_dir or args.base/"build-dedicated-network",args.publish)
