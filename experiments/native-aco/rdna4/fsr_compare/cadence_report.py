"""Reproduce the Dec 22 P1.3 YYSLS 4x PresentMon comparison from a local trace."""
import csv
import json
from pathlib import Path
import statistics as stats
import sys

folder=Path(sys.argv[1])
with (folder/'present-29480.csv').open(encoding='utf-8-sig') as f:
    trace=list(csv.DictReader(f))
routes=(folder/'route-29480.log').read_text()
events=(folder/'present-29480.log').read_text()
assert '[22:34:15.410]' in routes and '[22:34:40.998]' in routes
assert 'FPS limit through AntiLag2: 27776 us' in events

def seconds(t):
    h,m,s=t.split(':')
    return int(h)*3600+int(m)*60+float(s)

# --date_time on this machine shows 06:xx on the next date for game log
# timestamps 22:xx. Confirm using FG-off at 22:35:03 and cap at 22:35:46.
def time(r):
    return (seconds(r['CPUStartDateTime'].split()[-1])-8*3600)%86400

windows=[('XeFG ACO','22:34:24','22:34:38'),('FSR Fields','22:34:45','22:35:02'),
         ('FSR Fields · 144','22:36:20','22:36:36'),('144 · 复核 A','22:36:09','22:36:16'),
         ('144 · 复核 B','22:35:49','22:35:53')]
sets=[]
with (folder/'display.csv').open('w',encoding='utf-8-sig',newline='') as f:
    out=csv.writer(f)
    out.writerow(['mode','start','end','count','fps','mean_ms','adjacent_abs_difference_ms','sd_ms','p99_ms','max_ms','under5_percent','over12_count'])
    for name,start,end in windows:
        rows=[r for r in trace if seconds(start)<=time(r)<seconds(end)]
        assert rows and all(r['ProcessID']=='29480' and r['SwapChainAddress']=='0xA0B358B0' and
            r['PresentMode']=='Hardware: Independent Flip' and r['AllowsTearing']=='1' for r in rows)
        for line in events.splitlines():
            if seconds(start)<=seconds(line[1:line.index(']')])<seconds(end):
                assert not any(k in line for k in ('menu visibility','interpolation state changed','skip the present','FPS limit through'))
        v=[float(r['DisplayedTime']) for r in rows]
        assert min(v)>0
        avg=stats.mean(v)
        delta=stats.mean(abs(x-y) for x,y in zip(v,v[1:]))
        p99=stats.quantiles(v,n=100)[98]
        pct=sum(x<5 for x in v)*100/len(v)
        values=[1000/avg,avg,delta,stats.pstdev(v),p99,max(v),pct]
        out.writerow([name,start,end,len(v),*[round(x,4) for x in values],sum(x>12 for x in v)])
        sets.append(dict(name=name,span=start+' – '+end,v=v,stats=values))
page="""<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>燕云 · 4× 显示节奏对照</title><style>
*{box-sizing:border-box}body{margin:0;background:#10151b;color:#f1f5f7;font:15px/1.65 'Segoe UI','Microsoft YaHei',sans-serif}
main{max-width:1060px;margin:auto;padding:4vw}h1{font-size:clamp(22px,4vw,35px);line-height:1.3;margin:8px 0}h2{font-size:18px;margin:24px 0 8px}
small,p{color:#b8c6d1}small{font-size:13px}strong{color:#6ad7ba}section{background:#19222b;border:1px solid #30404c;border-radius:10px;padding:16px;margin:10px 0}
.flex{display:flex;justify-content:space-between;gap:12px;align-items:baseline;flex-wrap:wrap}
input{width:100%;accent-color:#6ad7ba}svg{width:100%;display:block;margin-top:6px}
table{width:100%;border-collapse:collapse;white-space:nowrap}th,td{text-align:right;padding:9px;font-variant-numeric:tabular-nums;border-bottom:1px solid #34414a}
td:first-child,th:first-child{text-align:left}th{color:#adbdc8;font-weight:400}b{font-weight:600}
</style><main>
<small>燕云十六声　/　RX 9070 XT　/　3840 × 2160 · 160 Hz　/　Nvngx 4× · P1.3</small>
<h1>锁到 144 FPS 后，显示间隔更均匀</h1>
<p>同一局游戏中，FSR Fields 的相邻帧显示时长平均差从 <strong>2.71 ms 降至 2.08 ms</strong>，接近 XeFG 的 2.12 ms。长帧仍偶尔出现。三段场景与镜头并非逐帧相同。</p>
<div style="overflow:auto"><table><thead><tr><th>路径</th><th>呈现 FPS</th><th>平均间隔</th><th>相邻平均差</th><th>低于 5 ms</th><th>P99</th><th>最长</th></tr></thead><tbody id="summary"></tbody></table></div>
<h2>逐帧显示时长</h2>
<div class="flex"><small>拖动查看每段相同相对位置的 96 次呈现。纵轴统一为 0–14 ms，超出值标红，虚线为 160 Hz 的 6.25 ms 周期。</small><output id="pos"></output></div>
<input type="range" min="0" max="100" value="0" id="at" aria-label="采样段相对位置"><div id="charts"></div>
<h2>如何读这组数据</h2>
<p>取 PresentMon 的 DisplayedTime，排除菜单、切换和暂停窗口。FPS 用 1000 除以平均显示时长。相邻平均差衡量长短帧交替幅度，越小越均匀。5 ms 仅作分布对比。三段均为同一交换链的 Independent Flip，允许撕裂，计数不能等同于显示器每秒完整扫描的画面数。没有采集屏幕图像或输入事件。</p>
<p>其余两段 144 FPS 样本的相邻平均差为 2.16 和 1.91 ms。限帧还会改变 GPU 余量与排队，单次对照无法精确区分刷新率上限、负载和 Streamline 呈现调度各自的影响。</p>
<h2>运动轨迹复核 · 独立回放</h2>
<p>两档匀速转镜头，每档 8 对真实帧，独立渲染 1/4、1/2、3/4 时刻作为参考。以理想步长 1 为基准，FSR 普通速度的四步均值依次为 1.0031、0.9969、0.9969、1.0031，快速旋转均为 1.0000。搜索步距为 0.025 个显示步长，结果描述全局运动，无法排除局部遮挡、细线和 UI 的误差。</p>
</main><script>
const sets=DATA,colors=['#92baff','#ffb86c','#6ad7ba'],at=document.querySelector('#at');
const n=x=>x.toFixed(2);
document.querySelector('#summary').innerHTML=sets.slice(0,3).map((a,i)=>{const [fps,avg,d,sd,p,m,sh]=a.stats;return '<tr><td style="color:'+colors[i]+'">'+a.name+'</td>'+[fps.toFixed(1),n(avg)+' ms',n(d)+' ms',sh.toFixed(1)+'%',n(p)+' ms',n(m)+' ms'].map(x=>'<td>'+x+'</td>').join('')+'</tr>'}).join('');
function draw(){document.querySelector('#pos').textContent=at.value+'%';document.querySelector('#charts').innerHTML=sets.slice(0,3).map((a,i)=>{
const start=Math.round((a.v.length-96)*at.value/100),v=a.v.slice(start,start+96),y=x=>105-7*Math.min(14,x);
return '<section><div class="flex"><b style="color:'+colors[i]+'">'+a.name+'</b><small>'+a.span+'　共 '+a.v.length+' 次　当前 '+(start+1)+'–'+(start+96)+'</small></div><svg viewBox="0 0 960 114" role="img" aria-label="'+a.name+' 显示间隔">'+[0,6.25,12].map(t=>'<path d="M42 '+y(t)+'H957" stroke="#526473" stroke-dasharray="4 4"/><text x="0" y="'+(y(t)+4)+'" fill="#b8c6d1" font-size="12">'+t+'</text>').join('')+'<polyline stroke="'+colors[i]+'" stroke-width="1.6" fill="none" points="'+v.map((t,j)=>(44+j*9.58)+','+y(t)).join(' ')+'"/>'+v.map((t,j)=>'<circle cx="'+(44+j*9.58)+'" cy="'+y(t)+'" r="2.7" fill="'+(t>14?'#ff6262':colors[i])+'"><title>#'+(start+j+1)+' · '+n(t)+' ms</title></circle>').join('')+'</svg></section>'}).join('')}
at.oninput=draw;draw();
</script></html>"""
(folder/'index.html').write_text(page.replace('DATA',json.dumps(sets,ensure_ascii=False)),encoding='utf8')
