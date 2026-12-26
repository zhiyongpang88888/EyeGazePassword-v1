import csv, sys, time, random
from pathlib import Path
from collections import deque
import cv2 as cv
import numpy as np
import mediapipe as mp
from PIL import Image, ImageDraw, ImageFont

def feature(frame, mesh):
    faces = mesh.process(cv.cvtColor(frame, cv.COLOR_BGR2RGB)).multi_face_landmarks
    if not faces: return None
    h,w = frame.shape[:2]
    xy = np.array([(p.x*w,p.y*h) for p in faces[0].landmark])
    if len(xy)<478: return None
    values=[]
    for a,b,top,bottom,i in [(33,133,159,145,468),(362,263,386,374,473)]:
        axis=xy[b]-xy[a]
        d=axis@axis
        if d<100 or np.linalg.norm(xy[bottom]-xy[top])<.105*np.sqrt(d): return None
        offset=xy[i]-(xy[a]+xy[b])/2
        values.append([offset@axis/d,offset@np.array([-axis[1],axis[0]])/d])
        normal=np.array([-axis[1],axis[0]])
        # Measure iris height relative to both lids and eye width.
        values[-1].append((xy[i]-(xy[top]+xy[bottom])/2)@normal/d)
    corners=(xy[33]+xy[263])/2
    span=np.linalg.norm(xy[33]-xy[263])
    if span<40: return None
    return np.r_[np.mean(values,axis=0),corners[1]/h,(xy[1,1]-corners[1])/span,span/w]

bias=0.0

def classify(x, centers):
    left,mid,right=centers
    # Works for either camera orientation. Positive bias expands the middle.
    if (x-mid)/(left-mid) > .5+bias: return 0
    return 2 if (x-mid)/(right-mid) > .5 else 1

def digit(group, slot):
    return group*3+slot+1

class Focus:
    def __init__(self,t):
        self.slot=None
        self.elapsed=0
        self.after=t+.95
        self.pending=None
        self.since=0
        self.samples=deque(maxlen=3)
        self.last=self.seen=t
        self.fresh=False

    def update(self,t,x,centers):
        dt=t-self.last
        self.last=t
        if t<self.after: return
        if t-self.seen>.20:
            self.samples.clear()
            self.pending=None
            self.fresh=False
            self.elapsed=0
            self.slot=None
        if x is None:
            self.pending=None
            self.fresh=False
            return
        self.seen=t
        self.samples.append(x)
        if len(self.samples)<3: return
        slot=classify(np.median(self.samples),centers)
        if self.slot is None:
            self.slot=slot
        elif slot!=self.slot:
            if self.pending!=slot:
                self.pending=slot
                self.since=t
            # Brief boundary jitter pauses the timer; decisive movement switches quickly.
            distance=abs(centers[slot]-centers[self.slot])
            close=abs(np.median(self.samples)-centers[slot]) < .32*distance
            if t-self.since < (.045 if close else .13):
                self.fresh=False
                return
            self.slot=slot
            self.elapsed=0
        elif self.fresh:
            self.elapsed+=min(dt,.09)
        self.pending=None
        self.fresh=True
        if self.elapsed>=.85: return slot

fonts={n:ImageFont.truetype('C:/Windows/Fonts/msyh.ttc',n) for n in [21,26,34,56,112]}
def view(mode,message,labels,active,progress,hint,ready=True):
    im=Image.new('RGB',(1280,800),'#091624')
    g=ImageDraw.Draw(im)
    mint='#63ebc9'
    def text(x,y,s,size,color='#eef6ff'):
        g.text((x,y),s,font=fonts[size],anchor='mm',fill=color)
    text(158,58,'凝视密码   /   横向版 2',26,mint)
    text(640,58,mode,26)
    text(1110,58,'双眼已定位' if ready else '请保持双眼可见',21,mint if ready else '#ffbc83')
    text(640,168,message,34)
    for i,label in enumerate(labels):
        x=42+i*404
        hot=active==i
        ink='#092539' if hot else '#f2f8ff'
        g.rounded_rectangle((x,254,x+386,554),32,fill=mint if hot else '#1b3046')
        text(x+193,400,label,56 if len(label)>1 else 112,ink)
        if hot:
            g.rounded_rectangle((x+40,504,x+346,513),5,fill='#40bba4')
            if progress>0:g.rectangle((x+40,504,x+40+306*min(progress,1),513),fill=ink)
    text(640,632,hint,26,mint)
    text(640,744,'空格  开始或暂停      Backspace  返回      R  清空      K  重新标定      Esc  退出',21,'#aabed1')
    return cv.cvtColor(np.asarray(im),cv.COLOR_RGB2BGR)

def run(mesh):
    global bias
    cap=cv.VideoCapture(0,cv.CAP_DSHOW)
    if not cap.isOpened(): cap=cv.VideoCapture(0)
    if not cap.isOpened(): raise RuntimeError('请关闭其他占用摄像头的程序')
    win='Gaze PIN - Horizontal 2'
    cv.namedWindow(win,cv.WINDOW_NORMAL)
    cv.setWindowProperty(win,cv.WND_PROP_FULLSCREEN,cv.WINDOW_FULLSCREEN)
    phase='intro'; group=None; pin=''; paused=False
    groups=['1  2  3','4  5  6','7  8  9']
    centers=[]; points=[]; trials=[]; hits=0; block=0; passes=[]
    log=open(time.strftime('horizontal-v2-%Y%m%d-%H%M%S.csv'),'x',newline='')
    writer=csv.writer(log)
    writer.writerow(['round','target','selected','correct'])
    try:
        while True:
            ok,frame=cap.read()
            if not ok: raise RuntimeError('摄像头读取失败')
            p=feature(frame,mesh)
            x=None if p is None else p[0]
            now=time.monotonic()
            labels=groups; active=None; progress=0
            if phase=='intro':
                mode='三点标定'; message='按空格开始，依次注视亮起的圆点'
                hint='保持头部稳定，只需左右移动视线'
            elif phase=='cal':
                mode='三点标定'; labels=['·','·','·']; active=len(centers)
                labels[active]='●'; message='看亮起的圆点，等待自动切换'
                hint=f'第 {len(passes)+1} / 2 轮    正在采集第 {active+1} / 3 个位置'
                t=now-start
                if t>.85 and x is not None: points.append(x)
                progress=min((t-.85)/1.3,len(points)/12)
                if progress>=1:
                    centers.append(float(np.median(points)))
                    start=now; points=[]
                    if len(centers)==3:
                        a,b=np.diff(centers)
                        if a*b<=0 or min(abs(a),abs(b))<=.006:
                            phase='retry'
                        elif not passes:
                            passes.append(centers); centers=[]
                        else:
                            centers=np.mean([passes[0],centers],axis=0).tolist()
                            a,b=np.diff(centers)
                            phase='ready' if a*b>0 and min(abs(a),abs(b))>.006 else 'retry'
            elif phase=='retry':
                mode='请重新标定'; message='三个方向的信号太接近或顺序异常'
                hint='保持头部稳定，按 K 重试'
            elif phase=='ready':
                mode='标定完成'; message='例如输入 6，先看中间的 4 5 6，再看右边的 6'
                hint='空格  测试九个数字      M  直接练习密码'
            elif phase=='score':
                mode='两级输入测试'; message=f'完整选对 {hits} / 9 个数字'
                hint='空格  再测一轮      M  练习密码'
            elif phase=='done':
                mode='密码练习'; message='验证通过' if pin=='1234' else '密码错误'
                hint='按 R 重新输入'
            else:
                testing=phase=='test'
                mode=(f'测试   {len(trials)+1} / 9      目标数字  {order[len(trials)]}' if testing
                      else '密码练习     '+' '.join('●'*len(pin)+'○'*(4-len(pin))))
                message='第一步   选择数字组' if group is None else '第二步   选择数字'
                if group is not None: labels=[str(digit(group,j)) for j in range(3)]
                hint='已暂停，按空格继续' if paused else ('准备中，请移向目标' if now<focus.after else '注视 0.85 秒确认')
                if not paused: hint+=f"     A 扩大左区   D 扩大中区   偏移 {bias:+.0%}"
                choice=None if paused else focus.update(now,x,centers)
                active=focus.slot; progress=focus.elapsed/.85
                if choice is not None:
                    if group is None: group=choice
                    else:
                        value=digit(group,choice); group=None
                        if testing:
                            target=order[len(trials)]
                            writer.writerow([block,target,value,int(value==target)]); log.flush()
                            hits+=int(value==target); trials.append(value)
                            if len(trials)==9: phase='score'
                        else:
                            pin+=str(value)
                            if len(pin)==4: phase='done'
                    focus=Focus(now)
            cv.imshow(win,view(mode,message,labels,active,progress,hint,x is not None))
            k=cv.waitKey(10)&255
            if k==27 or cv.getWindowProperty(win,cv.WND_PROP_VISIBLE)<1: break
            if k in (75,107) or (phase=='intro' and k==32):
                bias=0.0; phase='cal'; passes=[]; centers=[]; points=[]; start=time.monotonic()
            elif phase in ('ready','score') and k in (32,77,109):
                phase='test' if k==32 else 'pin'
                order=random.sample(range(1,10),9); trials=[]; hits=0; block+=1
                focus=Focus(now); paused=False; group=None; pin=''
            elif phase in ('test','pin','done'):
                if k in (65,97,68,100):
                    bias=round(max(-.2,min(.2,bias+(.05 if k in (68,100) else -.05))),2)
                elif k==32: paused=not paused
                elif k in (82,114):
                    group=None; pin=''
                    if phase=='done': phase='pin'
                elif k==8:
                    if group is not None: group=None
                    elif phase=='pin': pin=pin[:-1]
                else: continue
                focus=Focus(now)
    finally:
        log.close(); cap.release(); cv.destroyAllWindows()

if __name__=='__main__':
    with mp.solutions.face_mesh.FaceMesh(max_num_faces=1,refine_landmarks=True) as mesh:
        run(mesh)
