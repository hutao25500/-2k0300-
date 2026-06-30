#include "http_server.h"
#include "sd16w.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static uint16_t g_frame[SD16W_PIXELS];
static uint64_t g_id = 0;
static int g_temp = 0;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

void http_server_set_frame(const uint16_t *frame, uint64_t frame_id, int temp_mode) {
    pthread_mutex_lock(&g_lock);
    memcpy(g_frame, frame, sizeof(g_frame));
    g_id = frame_id;
    g_temp = temp_mode;
    pthread_mutex_unlock(&g_lock);
}

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;

    while (len > 0) {
        ssize_t w = send(fd, p, len, MSG_NOSIGNAL);
        if (w <= 0) return -1;
        p += w;
        len -= (size_t)w;
    }

    return 0;
}

static void handle_root(int c) {
    const char *html =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Cache-Control: no-store\r\n\r\n"

        "<!doctype html>"
        "<html>"
        "<head>"
        "<meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>双光查看器</title>"
        "<style>"
        "body{font-family:sans-serif;margin:20px;background:#111;color:#eee}"
        ".row{margin:10px 0;display:flex;gap:10px;align-items:center;flex-wrap:wrap}"
        "button{background:#333;color:#eee;border:1px solid #777;padding:7px 12px;border-radius:4px;font-size:15px}"
        "button.active{background:#0b74de;border-color:#58a6ff}"
        "#irCanvas{width:min(95vw,960px);border:1px solid #555;display:block;image-rendering:auto}"
        "#usb{display:none;width:min(95vw,960px);border:1px solid #555}"
        "</style>"
        "</head>"

        "<body>"
        "<h2>SD16W 红外 / USB 摄像头查看器</h2>"
        "<div class='row'>"
        "<button id=irBtn class=active>红外图像</button>"
        "<button id=usbBtn>USB摄像头</button>"
        "<button id=snapBtn>截取</button>"
        "<span id=s>正在连接...</span> | 帧号：<span id=f>0</span> | 时间：<span id=tm>--:--:--</span>"
        "</div>"

        "<canvas id=irCanvas width=320 height=240></canvas>"
        "<img id=usb>"

        "<script>"
        "const W=160,H=120,N=W*H,SCALE=2,VW=W*SCALE,VH=H*SCALE,MAX_BOXES=8;"
        "const irCanvas=document.getElementById('irCanvas'),ctx=irCanvas.getContext('2d'),"
        "off=document.createElement('canvas'),offctx=off.getContext('2d'),"
        "s=document.getElementById('s'),f=document.getElementById('f'),tm=document.getElementById('tm'),usb=document.getElementById('usb'),"
        "irBtn=document.getElementById('irBtn'),usbBtn=document.getElementById('usbBtn'),snapBtn=document.getElementById('snapBtn');"
        "off.width=W;off.height=H;"
        "const img=offctx.createImageData(W,H);"
        "ctx.imageSmoothingEnabled=true;"
        "ctx.imageSmoothingQuality='high';"
        "let mode='ir';"

        "let SHARPEN=1.30;"
        "let THERMAL_LO=0.02;"
        "let THERMAL_HI=0.985;"
        "let HOT_LEVEL=0.72;"
        "let EDGE_SIGMA=0.032;"
        "let EDGE_GAIN=0.12;"
        "let TEMPORAL=0.30;"
        "let prevEnhanced=null;"

        "function updateTime(){"
        "let d=new Date();"
        "let pad=n=>String(n).padStart(2,'0');"
        "tm.textContent=d.getFullYear()+'年'+pad(d.getMonth()+1)+'月'+pad(d.getDate())+'日 '+pad(d.getHours())+':'+pad(d.getMinutes())+':'+pad(d.getSeconds());"
        "}"
        "setInterval(updateTime,1000);"
        "updateTime();"

        "function captureTimeText(){"
        "let d=new Date();"
        "let pad=n=>String(n).padStart(2,'0');"
        "return d.getFullYear()+'年'+pad(d.getMonth()+1)+'月'+pad(d.getDate())+'日 '+pad(d.getHours())+':'+pad(d.getMinutes())+':'+pad(d.getSeconds());"
        "}"

        "function snapshotName(){"
        "let d=new Date();"
        "let pad=n=>String(n).padStart(2,'0');"
        "return (mode==='ir'?'红外':'摄像头')+'_截图_'+d.getFullYear()+pad(d.getMonth()+1)+pad(d.getDate())+'_'+pad(d.getHours())+pad(d.getMinutes())+pad(d.getSeconds())+'.png';"
        "}"

        "function makeStampedCanvas(srcCanvas){"
        "let c=document.createElement('canvas');"
        "c.width=srcCanvas.width;"
        "c.height=srcCanvas.height;"
        "let cx=c.getContext('2d');"
        "cx.drawImage(srcCanvas,0,0);"
        "let text='截图时间：'+captureTimeText();"
        "let fontSize=Math.max(13,Math.round(c.width*0.045));"
        "cx.font='bold '+fontSize+'px sans-serif';"
        "let pad=Math.max(6,Math.round(c.width*0.02));"
        "let metrics=cx.measureText(text);"
        "let boxW=metrics.width+pad*2;"
        "let boxH=fontSize+pad*2;"
        "cx.fillStyle='rgba(0,0,0,0.55)';"
        "cx.fillRect(0,0,boxW,boxH);"
        "cx.strokeStyle='rgba(255,255,255,0.75)';"
        "cx.lineWidth=1;"
        "cx.strokeRect(0,0,boxW,boxH);"
        "cx.fillStyle='white';"
        "cx.textBaseline='top';"
        "cx.fillText(text,pad,pad);"
        "return c;"
        "}"

        "function downloadCanvas(canvas){"
        "let stamped=makeStampedCanvas(canvas);"
        "let a=document.createElement('a');"
        "a.href=stamped.toDataURL('image/png');"
        "a.download=snapshotName();"
        "document.body.appendChild(a);"
        "a.click();"
        "document.body.removeChild(a);"
        "}"

        "function takeSnapshot(){"
        "try{"
        "if(mode==='ir'){"
        "downloadCanvas(irCanvas);"
        "s.textContent='已截取当前红外图像';"
        "}else{"
        "let w=usb.naturalWidth||320;"
        "let h=usb.naturalHeight||240;"
        "let c=document.createElement('canvas');"
        "c.width=w;"
        "c.height=h;"
        "let cx=c.getContext('2d');"
        "cx.drawImage(usb,0,0,w,h);"
        "downloadCanvas(c);"
        "s.textContent='已截取当前USB摄像头图像';"
        "}"
        "}catch(e){"
        "s.textContent='截取失败：USB摄像头画面可能不允许网页直接截图，请切换到红外图像再试';"
        "}"
        "}"

        "function setMode(m){"
        "mode=m;"
        "if(m==='ir'){"
        "irCanvas.style.display='block';"
        "usb.style.display='none';"
        "usb.src='';"
        "irBtn.className='active';"
        "usbBtn.className='';"
        "}else{"
        "irCanvas.style.display='none';"
        "usb.style.display='block';"
        "usb.crossOrigin='anonymous';"
        "usb.src='http://'+location.hostname+':8090/stream?'+Date.now();"
        "irBtn.className='';"
        "usbBtn.className='active';"
        "s.textContent='USB摄像头模式';"
        "}"
        "}"

        "irBtn.onclick=()=>setMode('ir');"
        "usbBtn.onclick=()=>setMode('usb');"
        "snapBtn.onclick=takeSnapshot;"

        "function color(t){"
        "t=Math.max(0,Math.min(1,t));"
        "const stops=["
        "[0.00,[12,8,35]],"
        "[0.12,[42,15,80]],"
        "[0.25,[92,20,92]],"
        "[0.38,[150,28,82]],"
        "[0.52,[205,55,55]],"
        "[0.66,[238,105,45]],"
        "[0.78,[252,165,70]],"
        "[0.90,[255,220,120]],"
        "[1.00,[255,255,235]]"
        "];"
        "for(let i=0;i<stops.length-1;i++){"
        "let a=stops[i],b=stops[i+1];"
        "if(t<=b[0]){"
        "let k=(t-a[0])/(b[0]-a[0]);"
        "return ["
        "(a[1][0]+(b[1][0]-a[1][0])*k)|0,"
        "(a[1][1]+(b[1][1]-a[1][1])*k)|0,"
        "(a[1][2]+(b[1][2]-a[1][2])*k)|0"
        "];"
        "}"
        "}"
        "return stops[stops.length-1][1];"
        "}"

        "function clamp(v,a,b){return Math.max(a,Math.min(b,v));}"

        "function percentile(values,p){"
        "let a=values.slice().sort((x,y)=>x-y);"
        "let i=Math.max(0,Math.min(a.length-1,Math.floor(a.length*p)));"
        "return a[i];"
        "}"

        "function blur3(v){"
        "let out=new Array(N);"
        "for(let y=0;y<H;y++){"
        "for(let x0=0;x0<W;x0++){"
        "let sum=0,wsum=0;"
        "for(let dy=-1;dy<=1;dy++){"
        "for(let dx=-1;dx<=1;dx++){"
        "let xx=clamp(x0+dx,0,W-1),yy=clamp(y+dy,0,H-1);"
        "let w=(dx===0&&dy===0)?4:((dx===0||dy===0)?2:1);"
        "sum+=v[yy*W+xx]*w;"
        "wsum+=w;"
        "}"
        "}"
        "out[y*W+x0]=sum/wsum;"
        "}"
        "}"
        "return out;"
        "}"

        "function median3(v){"
        "let out=new Array(N),a=new Array(9);"
        "for(let y=0;y<H;y++){"
        "for(let x0=0;x0<W;x0++){"
        "let k=0;"
        "for(let dy=-1;dy<=1;dy++){"
        "for(let dx=-1;dx<=1;dx++){"
        "let xx=clamp(x0+dx,0,W-1),yy=clamp(y+dy,0,H-1);"
        "a[k++]=v[yy*W+xx];"
        "}"
        "}"
        "a.sort((x,y)=>x-y);"
        "out[y*W+x0]=a[4];"
        "}"
        "}"
        "return out;"
        "}"

        "function edgeSmooth5(v,range){"
        "let out=new Array(N);"
        "let sigma=Math.min(3.0,Math.max(0.8,range*EDGE_SIGMA));"
        "let inv=1/(2*sigma*sigma);"
        "const sw=[1,2,3,2,1];"
        "for(let y=0;y<H;y++){"
        "for(let x0=0;x0<W;x0++){"
        "let center=v[y*W+x0],sum=0,wsum=0;"
        "for(let dy=-2;dy<=2;dy++){"
        "for(let dx=-2;dx<=2;dx++){"
        "let xx=clamp(x0+dx,0,W-1),yy=clamp(y+dy,0,H-1);"
        "let val=v[yy*W+xx];"
        "let diff=val-center;"
        "let w=sw[dx+2]*sw[dy+2]*Math.exp(-(diff*diff)*inv);"
        "sum+=val*w;"
        "wsum+=w;"
        "}"
        "}"
        "out[y*W+x0]=sum/wsum;"
        "}"
        "}"
        "return out;"
        "}"

        "function sobel(v){"
        "let out=new Array(N);"
        "for(let y=0;y<H;y++){"
        "for(let x0=0;x0<W;x0++){"
        "let xm=clamp(x0-1,0,W-1),xp=clamp(x0+1,0,W-1);"
        "let ym=clamp(y-1,0,H-1),yp=clamp(y+1,0,H-1);"
        "let a=v[ym*W+xm],b=v[ym*W+x0],c=v[ym*W+xp];"
        "let d=v[y*W+xm],ff=v[y*W+xp];"
        "let g=v[yp*W+xm],h=v[yp*W+x0],ii=v[yp*W+xp];"
        "let gx=-a+c-2*d+2*ff-g+ii;"
        "let gy=-a-2*b-c+g+2*h+ii;"
        "out[y*W+x0]=Math.sqrt(gx*gx+gy*gy);"
        "}"
        "}"
        "return out;"
        "}"

        "function enhanceThermal(raw){"
        "let clean=median3(raw);"
        "let rawLo=percentile(clean,0.05),rawHi=percentile(clean,0.95);"
        "let range=Math.max(1,rawHi-rawLo);"
        "let smooth=edgeSmooth5(clean,range);"
        "let base=blur3(smooth);"
        "let grad=sobel(smooth);"
        "let gradHi=Math.max(1,percentile(grad,0.92));"
        "let enhanced=new Array(N);"
        "for(let i=0;i<N;i++){"
        "let detail=clean[i]-base[i];"
        "let edge=clamp(grad[i]/gradHi,0,1);"
        "let gain=SHARPEN*(0.25+0.75*edge);"
        "enhanced[i]=smooth[i]+detail*gain;"
        "}"
        "let local=edgeSmooth5(enhanced,range);"
        "for(let i=0;i<N;i++){"
        "let edge=clamp(grad[i]/gradHi,0,1);"
        "enhanced[i]=enhanced[i]*(0.55+0.35*edge)+local[i]*(0.45-0.35*edge);"
        "if(prevEnhanced)enhanced[i]=prevEnhanced[i]*TEMPORAL+enhanced[i]*(1-TEMPORAL);"
        "}"
        "prevEnhanced=enhanced.slice();"
        "return {data:enhanced,edge:grad,edgeHi:gradHi};"
        "}"

        "function closeBox(a,b,g){"
        "return !(a.x1+g<b.x0||b.x1+g<a.x0||a.y1+g<b.y0||b.y1+g<a.y0);"
        "}"

        "function mergeBoxes(boxes){"
        "let changed=true,gap=6;"
        "while(changed){"
        "changed=false;"
        "for(let i=0;i<boxes.length;i++){"
        "for(let j=i+1;j<boxes.length;j++){"
        "if(closeBox(boxes[i],boxes[j],gap)){"
        "boxes[i]={"
        "x0:Math.min(boxes[i].x0,boxes[j].x0),"
        "y0:Math.min(boxes[i].y0,boxes[j].y0),"
        "x1:Math.max(boxes[i].x1,boxes[j].x1),"
        "y1:Math.max(boxes[i].y1,boxes[j].y1),"
        "count:boxes[i].count+boxes[j].count,"
        "peak:Math.max(boxes[i].peak,boxes[j].peak)"
        "};"
        "boxes.splice(j,1);"
        "changed=true;"
        "break;"
        "}"
        "}"
        "if(changed)break;"
        "}"
        "}"
        "return boxes;"
        "}"

        "function findHotBoxes(raw,lo,hi){"
        "let range=hi-lo;"
        "let th=lo+range*HOT_LEVEL;"
        "let seen=new Uint8Array(N),boxes=[];"
        "for(let start=0;start<N;start++){"
        "if(seen[start]||raw[start]<th)continue;"
        "let q=[start],head=0;"
        "seen[start]=1;"
        "let x0=start%W,y0=(start/W)|0,x1=x0,y1=y0,count=0,peak=raw[start];"
        "while(head<q.length){"
        "let i=q[head++],px=i%W,py=(i/W)|0;"
        "count++;"
        "if(px<x0)x0=px;"
        "if(px>x1)x1=px;"
        "if(py<y0)y0=py;"
        "if(py>y1)y1=py;"
        "if(raw[i]>peak)peak=raw[i];"
        "let nb;"
        "if(px>0){nb=i-1;if(!seen[nb]&&raw[nb]>=th){seen[nb]=1;q.push(nb);}}"
        "if(px<W-1){nb=i+1;if(!seen[nb]&&raw[nb]>=th){seen[nb]=1;q.push(nb);}}"
        "if(py>0){nb=i-W;if(!seen[nb]&&raw[nb]>=th){seen[nb]=1;q.push(nb);}}"
        "if(py<H-1){nb=i+W;if(!seen[nb]&&raw[nb]>=th){seen[nb]=1;q.push(nb);}}"
        "}"
        "let bw=x1-x0+1,bh=y1-y0+1;"
        "if(count>=25&&bw>=5&&bh>=5)boxes.push({x0,y0,x1,y1,count,peak});"
        "}"
        "boxes=mergeBoxes(boxes);"
        "boxes.sort((a,b)=>b.count-a.count);"
        "return boxes.slice(0,MAX_BOXES);"
        "}"

        "async function loop(){"
        "if(mode!=='ir'){setTimeout(loop,200);return;}"
        "try{"
        "let r=await fetch('/frame.raw?'+Date.now());"
        "let id=r.headers.get('X-Frame-Id')||'0';"
        "let temp=r.headers.get('X-Temp-Mode')==='1';"
        "let b=new Uint8Array(await r.arrayBuffer());"
        "if(id==='0'){s.textContent='等待第一帧图像';setTimeout(loop,120);return;}"
        "if(b.length!==38400)throw new Error('帧数据长度异常 '+b.length);"

        "let raw=[],mn=65535,mx=0;"
        "for(let i=0;i<N;i++){"
        "let n=(b[i*2]<<8)|b[i*2+1];"
        "raw[i]=n;"
        "if(n<mn)mn=n;"
        "if(n>mx)mx=n;"
        "}"

        "let proc=enhanceThermal(raw);"
        "let enhanced=proc.data;"
        "let lo=percentile(enhanced,THERMAL_LO);"
        "let hi=percentile(enhanced,THERMAL_HI);"
        "if(hi<=lo)hi=lo+1;"
        "let d=hi-lo;"

        "let rawLo=percentile(raw,0.02);"
        "let rawHi=percentile(raw,0.98);"
        "let boxes=findHotBoxes(raw,rawLo,rawHi);"

        "for(let i=0;i<N;i++){"
        "let t=(enhanced[i]-lo)/d;"
        "let e=clamp(proc.edge[i]/proc.edgeHi,0,1);"
        "t=clamp(t+EDGE_GAIN*(e-0.55),0,1);"
        "let rgb=color(t);"
        "img.data[i*4]=rgb[0];"
        "img.data[i*4+1]=rgb[1];"
        "img.data[i*4+2]=rgb[2];"
        "img.data[i*4+3]=255;"
        "}"
        "offctx.putImageData(img,0,0);"
        "ctx.clearRect(0,0,VW,VH);"
        "ctx.imageSmoothingEnabled=true;"
        "ctx.imageSmoothingQuality='high';"
        "ctx.drawImage(off,0,0,W,H,0,0,VW,VH);"

        "ctx.strokeStyle='white';"
        "ctx.fillStyle='white';"
        "ctx.lineWidth=2;"
        "ctx.font='14px sans-serif';"
        "for(let bi=0;bi<boxes.length;bi++){"
        "let box=boxes[bi],pad=3;"
        "let bx0=Math.max(0,box.x0-pad),by0=Math.max(0,box.y0-pad);"
        "let bx1=Math.min(W-1,box.x1+pad),by1=Math.min(H-1,box.y1+pad);"
        "let bw=Math.max(8,bx1-bx0+1),bh=Math.max(8,by1-by0+1);"
        "let sx=bx0*SCALE,sy=by0*SCALE,sw=bw*SCALE,sh=bh*SCALE;"
        "ctx.strokeRect(sx,sy,sw,sh);"
        "if(bi<3){"
        "let label=temp?((box.peak/10-273).toFixed(1)+'℃'):('灰度 '+Math.round(box.peak));"
        "ctx.fillText(label,Math.min(VW-84,sx+sw+4),Math.max(16,sy+16));"
        "}"
        "}"

        "if(temp){"
        "s.textContent='红外正常  最低温='+(mn/10-273).toFixed(1)+'℃  最高温='+(mx/10-273).toFixed(1)+'℃  原始值='+mn+'..'+mx+'  高温区域='+boxes.length;"
        "}else{"
        "s.textContent='灰度正常  最小值='+mn+'  最大值='+mx+'  高温区域='+boxes.length;"
        "}"
        "f.textContent=id;"
        "}catch(e){s.textContent=e.message||e;}"
        "setTimeout(loop,120);"
        "}"
        "loop();"
        "</script>"
        "</body>"
        "</html>";

    send_all(c, html, strlen(html));
}

static void handle_frame(int c) {
    uint16_t local[SD16W_PIXELS];
    uint64_t id;
    int temp;

    pthread_mutex_lock(&g_lock);
    memcpy(local, g_frame, sizeof(local));
    id = g_id;
    temp = g_temp;
    pthread_mutex_unlock(&g_lock);

    char hdr[256];
    int n = snprintf(hdr,
                     sizeof(hdr),
                     "HTTP/1.1 200 OK\r\n"
                     "Content-Type: application/octet-stream\r\n"
                     "Cache-Control: no-store\r\n"
                     "X-Frame-Id: %llu\r\n"
                     "X-Temp-Mode: %d\r\n"
                     "Content-Length: %zu\r\n\r\n",
                     (unsigned long long)id,
                     temp,
                     sizeof(local));

    if (send_all(c, hdr, (size_t)n) != 0) return;

    for (int i = 0; i < SD16W_PIXELS; ++i) {
        uint8_t be[2] = {
            (uint8_t)(local[i] >> 8),
            (uint8_t)(local[i] & 0xff)
        };

        if (send_all(c, be, 2) != 0) return;
    }
}

static void *server_thread(void *arg) {
    int port = *(int *)arg;
    free(arg);

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        perror("http socket");
        return NULL;
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = INADDR_ANY;
    a.sin_port = htons((uint16_t)port);

    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s, 8) != 0) {
        perror("http bind/listen");
        close(s);
        return NULL;
    }

    fprintf(stderr, "HTTP viewer: http://<board-ip>:%d/\n", port);

    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) continue;

        char req[512];
        ssize_t r = recv(c, req, sizeof(req) - 1, 0);
        if (r <= 0) {
            close(c);
            continue;
        }

        req[r] = 0;

        if (strncmp(req, "GET /frame.raw", 14) == 0) {
            handle_frame(c);
        } else {
            handle_root(c);
        }

        close(c);
    }

    return NULL;
}

int http_server_start(int port) {
    pthread_t th;
    int *p = malloc(sizeof(int));
    if (!p) return -1;

    *p = port;

    if (pthread_create(&th, NULL, server_thread, p) != 0) {
        free(p);
        return -1;
    }

    pthread_detach(th);
    return 0;
}