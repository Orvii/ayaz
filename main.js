/* Ayaz site: hand-written SVG animation, no libraries. */
const $=(s,r=document)=>r.querySelector(s),$$=(s,r=document)=>[...r.querySelectorAll(s)];
const NS='http://www.w3.org/2000/svg',TAU=Math.PI*2;
const el=(n,a={},p)=>{const e=document.createElementNS(NS,n);for(const k in a)e.setAttribute(k,a[k]);p&&p.append(e);return e};
const clamp=(x,a=0,b=1)=>Math.min(b,Math.max(a,x)),lerp=(a,b,t)=>a+(b-a)*t;
const smooth=(a,b,x)=>{x=clamp((x-a)/(b-a));return x*x*(3-2*x)};
const still=matchMedia('(prefers-reduced-motion:reduce)').matches;
let seed=7;const rnd=()=>(seed=(seed*16807)%2147483647)/2147483647;
/* closed smooth curve through points */
const closed=p=>{const n=p.length;let d=`M${p[0][0].toFixed(1)} ${p[0][1].toFixed(1)}`;for(let i=0;i<n;i++){const a=p[(i-1+n)%n],b=p[i],c=p[(i+1)%n],e=p[(i+2)%n];d+=`C${(b[0]+(c[0]-a[0])/6).toFixed(1)} ${(b[1]+(c[1]-a[1])/6).toFixed(1)} ${(c[0]-(e[0]-b[0])/6).toFixed(1)} ${(c[1]-(e[1]-b[1])/6).toFixed(1)} ${c[0].toFixed(1)} ${c[1].toFixed(1)}`}return d+'Z'};

/* --- the fox: bend the traced outline instead of swapping frames --- */
const foxParts=['tail','body','dark'].map(k=>({k,node:$('.f-'+k),toks:FOX[k].match(/[A-Za-z]|-?\d+(?:\.\d+)?/g)}));
function rot(p,cx,cy,a){const c=Math.cos(a),s=Math.sin(a),x=p[0]-cx,y=p[1]-cy;p[0]=cx+x*c-y*s;p[1]=cy+x*s+y*c}
function bend(x,y,t,k){
  const p=[x,y],s=Math.sin(t);
  // tail and haunch: a wave that travels to the tip
  let ph=Math.atan2(y-510,x-430);let u=((-1.75-ph)%TAU+TAU)%TAU/4.4;
  if(k==='tail'||(k==='body'&&x<285&&!(x>240&&y>445))){u=Math.min(u,k==='tail'&&y<340&&x>300?.05:1.2);const w=u*u*26*Math.sin(t-u*3.4);p[0]+=Math.cos(ph)*w;p[1]+=Math.sin(ph)*w}
  if(k==='tail')return p;
  rot(p,655,395,.2*s*smooth(640,800,x)*smooth(325,350,y)*(y<470));                 // front leg
  if(x>240&&x<450&&y>400)rot(p,410,430,-.24*s*smooth(425,570,y));                   // hind leg
  rot(p,590,340,.05*Math.sin(t+.8)*smooth(350,240,y)*smooth(480,600,x));           // head
  return p}
function drawFox(t){for(const f of foxParts){let o='',q=[];for(const k of f.toks){if(k>='A'){o+=k}else{q.push(+k);if(q.length==2){const p=bend(q[0],q[1],t,f.k);o+=p[0].toFixed(1)+' '+p[1].toFixed(1)+' ';q=[]}}}f.node.setAttribute('d',o)}}

/* --- sky --- */
const stars=$('#stars');for(let i=0;i<70;i++){const c=el('circle',{cx:rnd()*1440,cy:rnd()*rnd()*820,r:.7+rnd()*1.7,fill:'#f6f1ea'},stars);c.style.animationDelay=-rnd()*8+'s';c.style.animationDuration=2+rnd()*5+'s'}
/* aurora: two curtains built from soft upright rays */
const rays=[];for(let k=1;k>=0;k--)for(let i=0;i<24;i++)rays.push({k,i,r:rnd(),n:el('ellipse',{rx:k?110:78,fill:`url(#ray${k})`},$('#aurora'))});
function aurora(t){for(const a of rays){const u=a.i/23,s=t*(a.k?.13:.19)+a.k*2.4,x=-60+u*1560+Math.sin(u*9+s*1.6)*46;const y=(a.k?250:330)+Math.sin(u*6.4+s)*82+Math.sin(u*13-s*1.5)*24;const h=130+110*(.5+.5*Math.sin(u*21+s*3.1+a.r*2));
  a.n.setAttribute('cx',x.toFixed(1));a.n.setAttribute('cy',(y-h*.6).toFixed(1));a.n.setAttribute('ry',h.toFixed(1));a.n.setAttribute('opacity',(.1+.34*Math.pow(.5+.5*Math.sin(u*8-s*2.2+a.r),1.5)).toFixed(3))}}
const snowSvg=$('#snow'),flakes=Array.from({length:innerWidth<800?26:54},()=>({x:rnd(),y:rnd(),z:.3+rnd()*.7,n:el('circle',{fill:'#f6f1ea'},snowSvg)}));
flakes.forEach(f=>{f.n.setAttribute('r',f.z*2.6);f.n.setAttribute('opacity',f.z*.6)});
let gust=.15,gustTo=.15;
function snow(dt,t){const W=innerWidth,H=innerHeight;for(const f of flakes){f.y=(f.y+dt*.05*f.z)%1.04;f.x=(f.x+dt*f.z*(.012+gust*.16)+1)%1.04;f.n.setAttribute('cx',(f.x*W+Math.sin(t*.8+f.z*30)*14).toFixed(1));f.n.setAttribute('cy',(f.y*H-10).toFixed(1))}}
const hex=h=>[1,3,5].map(i=>parseInt(h.substr(i,2),16)),mix=(a,b,t)=>{a=hex(a);b=hex(b);return`rgb(${a.map((v,i)=>Math.round(lerp(v,b[i],t)))})`};
const skyKeys=[[0,'#0a1633','#13265a','#24568c'],[.25,'#0a1633','#122c5c','#1d5a7c'],[.5,'#0d1a40','#1a2f6a','#2b4a8c'],[.8,'#121c4a','#2c2f72','#5a4a90'],[1,'#17265c','#4a4588','#f29a7e']];
const moon=$('#moon');
$('#shade').setAttribute('d','M14 -41.7A44 44 0 1 1 -39 20A40 40 0 0 0 14 -41.7Z');$('#shade').setAttribute('opacity','.16');
function sky(p){let i=0;while(i<skyKeys.length-2&&p>skyKeys[i+1][0])i++;const a=skyKeys[i],b=skyKeys[i+1],t=clamp((p-a[0])/(b[0]-a[0]));const s=$('#sky').style;s.setProperty('--t',mix(a[1],b[1],t));s.setProperty('--m',mix(a[2],b[2],t));s.setProperty('--b',mix(a[3],b[3],t));
  $('#heaven').style.opacity=1-smooth(.82,1,p)*.85;
  $('#aurora').style.opacity=lerp(1,.3,smooth(.04,.2,p));
  const small=innerWidth<821,mxp=small?.5:p<.45?lerp(.69,.5,smooth(0,.42,p)):lerp(.5,.86,smooth(.46,.62,p));moon.style.transform=`translate(${(innerWidth*mxp-(small?22:40)).toFixed(1)}px,${((small?14:innerHeight*.045)+smooth(.86,1,p)*innerHeight).toFixed(1)}px)`}

/* --- rolling hills --- */
const wave=(x,k,s)=>Math.sin(x*.0043*k+s)*.55+Math.sin(x*.0101*k+s*2.3)*.3;
function hills(svg,t,speeds,base){$$('path',svg).forEach((p,k)=>{let d='M0 330';for(let i=0;i<=48;i++){const x=i*30;d+=`L${x} ${(base[k]+wave(x+t*speeds[k],1+k*.25,k*1.9)*46).toFixed(1)}`}p.setAttribute('d',d+'L1440 330Z')})}

/* --- trail through the four steps --- */
const run=$('#run'),trail=$('#trail'),ghost=$('.ghost',trail),live=$('.live',trail),guide=$('#guide');let tl=0;
function layTrail(){const b=run.getBoundingClientRect(),pts=$$('.ic',run).map(i=>{const r=i.getBoundingClientRect();return[r.left+r.width/2-b.left,r.top+r.height/2-b.top]});
  const W=b.width,small=W<821,hb=$('.head',run),all=[[W*(small?.62:.44),hb.offsetTop+hb.offsetHeight+(small?16:26)],...pts,[W*.5,b.height]];let d=`M${all[0]}`;
  for(let i=1;i<all.length;i++){const a=all[i-1],c=all[i],m=(c[1]-a[1])*.72;d+=`C${a[0]} ${a[1]+m} ${c[0]} ${c[1]-m} ${c[0]} ${c[1]}`}
  ghost.setAttribute('d',d);live.setAttribute('d',d);tl=live.getTotalLength();live.style.strokeDasharray=tl+' '+tl}
function walk(){const b=run.getBoundingClientRect();const y=innerHeight*.62-b.top;let lo=0,hi=tl;for(let i=0;i<14;i++){const m=(lo+hi)/2;live.getPointAtLength(m).y<y?lo=m:hi=m}
  live.style.strokeDashoffset=tl-lo;const p=live.getPointAtLength(lo),q=live.getPointAtLength(Math.min(tl,lo+4)),dir=q.x>=p.x-.2?1:-1;
  guide.setAttribute('x',-48);guide.setAttribute('y',-62);walk.d=lerp(walk.d??dir,dir,still?1:.12);
  guideWrap.setAttribute('transform',`translate(${p.x.toFixed(1)} ${p.y.toFixed(1)}) scale(${(Math.abs(walk.d)<.15?.15*dir:walk.d).toFixed(3)} 1) rotate(14)`)}
const guideWrap=el('g',{},trail);guideWrap.append(guide);
function seal(t){const pts=[];for(let i=0;i<24;i++){const a=i/24*TAU+t*.25,r=i%2?70:86;pts.push([Math.cos(a)*r,Math.sin(a)*r])}$('.seal').setAttribute('d',closed(pts))}

/* --- texture orbits: lap time in seconds = measured milliseconds --- */
const rings=$('#rings');[[290,7.2,'#f6f1ea'],[228,6.2,'#ff9c8a'],[166,3.4,'#8fded0'],[104,3.0,'#ffb35c']].forEach(([r,s,c])=>{el('circle',{r,class:'track'},rings);const g=el('g',{class:'comet'},rings);g.style.animationDuration=s+'s';
  for(let i=26;i>=0;i--){const a=-i*7/r*1.55;el('circle',{cx:(Math.cos(a)*r).toFixed(1),cy:(Math.sin(a)*r).toFixed(1),r:(15*(1-i/29)).toFixed(1),fill:c,opacity:i?(.55*(1-i/27)).toFixed(2):1},g)}});
const core=Array.from({length:16},(_,i)=>el('circle',{r:7,fill:['#f6f1ea','#8fded0','#6fb7e8','#ffb35c'][(i+(i>>2))%4]},rings));
function block(t){const k=smooth(-.5,.5,Math.sin(t*.8));core.forEach((c,i)=>{const gx=(i%4-1.5)*21,gy=((i>>2)-1.5)*21,a=i/16*TAU+t*.5,r=i%2?56:32;c.setAttribute('cx',lerp(gx,Math.cos(a)*r,k).toFixed(1));c.setAttribute('cy',lerp(gy,Math.sin(a)*r,k).toFixed(1))})}
$$('#laps li').forEach(l=>{const on=v=>()=>{rings.classList.toggle('pick',v);$$('.comet',rings).forEach((c,i)=>c.classList.toggle('on',v&&i==l.dataset.i))};l.onpointerenter=on(true);l.onpointerleave=on(false)});

/* --- weather --- */
const trees=Array.from({length:15},(_,i)=>({x:40+i*98+rnd()*46,h:120+rnd()*150,s:rnd()*6,n:el('path',{fill:i%3?'#122450':'#1b4a6b'},$('.trees'))})).sort((a,b)=>a.h-b.h);
const gusts=Array.from({length:17},(_,i)=>({y:20+rnd()*330,o:rnd()*1900,l:120+rnd()*240,v:.6+rnd()*.8,n:el('path',{'stroke-width':2+rnd()*3},$('.gusts'))}));
const gy=(x,k)=>k?430+Math.sin(x*.0045+1)*24:395+Math.sin(x*.006)*26;
{let a='M0 530',b='M0 530';for(let x=0;x<=1440;x+=40){a+=`L${x} ${gy(x,1).toFixed(1)}`;b+=`L${x} ${gy(x,0).toFixed(1)}`}$('.ground').setAttribute('d',a+'L1440 530Z');$('.ground2').setAttribute('d',b+'L1440 530Z')}
function weather(t){gust=lerp(gust,gustTo,still?1:.04);for(const T of trees){const base=gy(T.x,1)+14,lean=gust*(.3+.09*Math.sin(t*(1.5+gust*4)+T.s));const at=(u,w)=>{const b=lean*u*u*T.h*1.1;return[T.x+b+w,base-T.h*u*(1-lean*u*.35)]};
    const L=[],R=[];for(let i=0;i<4;i++){const u=.1+i*.21,w=T.h*.27*(1-i*.21);L.push(at(u,-w),at(u+.17,-w*.5));R.push(at(u,w),at(u+.17,w*.5))}
    T.n.setAttribute('d',closed([...L,at(1,0),...R.reverse(),at(.06,6),at(-.05,6),at(-.05,-6),at(.06,-6)]))}
  for(const g of gusts){const x=(g.o+t*g.v*(60+gust*900))%1900-260,A=9+gust*8,l=g.l*(.6+gust);g.n.setAttribute('d',`M${x.toFixed(0)} ${g.y.toFixed(0)}q${(l/4).toFixed(0)} ${-A} ${(l/2).toFixed(0)} 0t${(l/2).toFixed(0)} 0`);g.n.setAttribute('opacity',(.08+gust*.5).toFixed(2))}}
const says=['Calm. Your current settings stay as they are, and Ayaz picks how the CPU waits.','A light breeze. The CPU sleeps while it waits, which leaves more room for a stream or a call.','A sharp wind. VSync is off for the lowest delay, so some tearing is possible.','Full storm. Every frame it can get: no FPS overlay and no custom textures.'],force=[.12,.32,.68,1.05];
const tabs=$$('.tabs button'),under=$('#under path');let uw=null;
function choose(i){tabs.forEach((b,k)=>b.setAttribute('aria-pressed',k===i));$('#forecast').textContent=says[i];gustTo=force[i];choose.b=tabs[i]}
function underline(t){const b=choose.b,to=[b.offsetLeft,b.offsetTop+b.offsetHeight+3,b.offsetWidth];uw=uw&&!still?uw.map((v,i)=>lerp(v,to[i],.14)):to;const[x,y,w]=uw,a=5+gust*5,q=w/6;const s=Math.sin(t*3)*a;under.setAttribute('d',`M${x} ${y}q${q/2} ${s} ${q} 0t${q} 0t${q} 0t${q} 0t${q} 0t${q} 0`)}
tabs.forEach((b,i)=>b.onclick=()=>choose(i));choose(0);

/* --- things you can change --- */
const blobs=$$('.blob'),cur=$('.cursor'),sw=$('.swirl'),pings=$$('.ping circle'),goo=$$('.goo3 circle'),pan=$('.pan');const swl=sw.getTotalLength();
function yours(t){blobs.forEach((b,k)=>{const p=[];for(let i=0;i<9;i++){const a=i/9*TAU,r=122+13*Math.sin(t*.9+i*2.2+k*1.7)+8*Math.sin(t*.6-i*1.3+k);p.push([Math.cos(a)*r,Math.sin(a)*r])}b.setAttribute('d',closed(p))});
  const u=(1-Math.cos((t*.22%1)*TAU))/2,q=sw.getPointAtLength(u*swl);sw.style.strokeDashoffset=1.1-u*1.1+.0;cur.setAttribute('transform',`translate(${q.x.toFixed(1)} ${q.y.toFixed(1)})`);
  pings.forEach((c,i)=>{const v=(t*.35+i/3)%1;c.setAttribute('r',(12+v*88).toFixed(1));c.setAttribute('opacity',(1-v)*.6);c.setAttribute('cy',34);c.setAttribute('transform','translate(0 24) scale(1 .42)')});
  goo.forEach((c,i)=>{if(!i)return;const a=t*.9+i*TAU/3,r=30+34*Math.sin(t*1.1+i*1.4);c.setAttribute('cx',(Math.cos(a)*r).toFixed(1));c.setAttribute('cy',(Math.sin(a)*r).toFixed(1))});
  pan.setAttribute('transform',`translate(${(Math.sin(t*.7)*70).toFixed(1)} ${(Math.sin(t*1.1)*5).toFixed(1)})`)}

/* --- fair play --- */
$$('.fair s').forEach((s,i)=>{const v=el('svg',{viewBox:'0 0 400 40',preserveAspectRatio:'none','aria-hidden':'true'});el('path',{pathLength:1,d:['M4 24C90 8 150 34 230 18S360 14 396 22','M4 18C70 30 160 8 240 22S350 28 396 16','M4 22C110 12 170 30 250 20S340 10 396 24','M4 20C60 10 190 32 270 18S370 26 396 18'][i]},v);s.append(v)});
let mx=0,my=0;addEventListener('pointermove',e=>{mx=e.clientX/innerWidth-.5;my=e.clientY/innerHeight-.5},{passive:true});
const lid=$('#lid'),face=$('#face');
function look(t){const b=t%4.6;const shut=b<.22||(b>.42&&b<.56);lid.style.opacity=shut?1:0;face.style.transform=`translate(${(mx*16).toFixed(1)}px,${(my*12+Math.sin(t*1.2)*5).toFixed(1)}px)`}

/* --- Orvii loop: a cord woven over and under the letters --- */
const backs=[],fronts=[];const cord=(g,arr,mask)=>{[['#24336f',17],['#ffb35c',9]].forEach(([c,w])=>arr.push(el('path',{fill:'none',stroke:c,'stroke-width':w,'stroke-linecap':'round','stroke-opacity':w>10?.55:1},g)))};
cord($('.back'),backs);cord($('.front'),fronts);const beads=[0,1,2].map(()=>el('circle',{r:11,fill:'#f6f1ea'},$('.front')));
function cordAt(u,t){const a=u*TAU;return[500+Math.cos(a)*478,150+Math.sin(a)*66+Math.sin(a*5+t*.9)*34]}
function weave(t){const seg=[[],[]];for(let i=0;i<=150;i++){const u=i/150,p=cordAt(u,t),f=Math.sin(u*TAU)>0?1:0;(seg[f]).push(p)}
  // split the upper half so it always stays behind, the lower half in front
  const ln=(q)=>{let d='',l=null;for(const p of q){d+=(l&&Math.hypot(p[0]-l[0],p[1]-l[1])<60?'L':'M')+p[0].toFixed(1)+' '+p[1].toFixed(1);l=p}return d};
  const b=ln(seg[0]),f=ln(seg[1]);backs.forEach(p=>p.setAttribute('d',b));fronts.forEach(p=>p.setAttribute('d',f));
  beads.forEach((c,i)=>{const u=(t*.07+i/3)%1,p=cordAt(u,t);c.setAttribute('cx',p[0].toFixed(1));c.setAttribute('cy',p[1].toFixed(1));c.setAttribute('opacity',Math.sin(u*TAU)>0?1:0)})}

/* --- loop --- */
const scenes=$$('.scene');const seen=new Set();new IntersectionObserver(es=>es.forEach(e=>{e.isIntersecting?seen.add(e.target.id):seen.delete(e.target.id);if(e.target.id==='fair'&&e.isIntersecting)e.target.classList.add('in')}),{threshold:.02}).observe&&scenes.forEach((s=>{const io=new IntersectionObserver(([e])=>{e.isIntersecting?seen.add(s.id):seen.delete(s.id);if(s.id==='fair'&&e.intersectionRatio>.35)s.classList.add('in')},{threshold:[.02,.4]});io.observe(s)}));
const runner=$('#runner'),home=$('#home'),sun=$('.sun'),dawn=$('#orvii');
const coverHills=$('#top .hills'),dawnHills=$('#orvii .hills');
let tick=2;
function frame(t,dt){
  const max=document.documentElement.scrollHeight-innerHeight,p=clamp(scrollY/max);sky(p);
  drawFox(t*3.1);
  if(p<.86&&(tick=(tick+1)%3)===0)aurora(t);snow(dt,t);
  if(seen.has('top')){hills(coverHills,t,[14,42,130],[120,185,238]);const e=still?1:1-Math.pow(1-clamp((t-.3)/1.7),3),leap=Math.sin(t*1.55);
    runner.style.transform=`translate(${(-(1-e)*innerWidth*.9+mx*-18).toFixed(1)}px,${(-Math.sin(e*Math.PI)*innerHeight*.18+leap*17+scrollY*.12).toFixed(1)}px) rotate(${(Math.cos(t*1.55)*3.4-(1-e)*16).toFixed(2)}deg)`}
  if(seen.has('run')){walk();seal(t)}
  if(seen.has('textures'))block(t);
  if(seen.has('profiles')){weather(t);underline(t)}else gust=lerp(gust,.15,.02);
  if(seen.has('yours'))yours(t);
  if(seen.has('fair'))look(t);
  if(seen.has('orvii')){weave(t);hills(dawnHills,t,[5,10,0],[90,150,190]);const r=dawn.getBoundingClientRect(),q=clamp(1-r.top/innerHeight);sun.style.transform=`translateY(${lerp(46,-2,q*q)}vh)`;
    const W=innerWidth,H=dawnHills.getBoundingClientRect().height,x=still?W*.72:((t*W*.06)%(W+400))-200,vx=x/W*1440,yy=(150+wave(vx+t*10,1.25,1.9)*46)/320*H;home.style.transform=`translate(${x.toFixed(1)}px,${(-(H-yy)+home.clientHeight*.2-Math.abs(Math.sin(t*2.4))*16).toFixed(1)}px)`}
}
addEventListener('resize',()=>{layTrail();if(still)frame(1.2,0)});document.fonts?.ready.then(layTrail);addEventListener('load',layTrail);layTrail();
scenes.forEach(s=>seen.add(s.id));frame(still?1.2:.01,0);
if(still)addEventListener('scroll',()=>frame(1.2,0),{passive:true});
else{let last=0;const t0=performance.now();requestAnimationFrame(function go(n){const t=(n-t0)/1000,dt=Math.min(.05,t-last);last=t;frame(Math.max(.01,t),Math.max(0,dt));requestAnimationFrame(go)})}
