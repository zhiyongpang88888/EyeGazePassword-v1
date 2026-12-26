#pragma once
#pragma comment(lib,"gdi32.lib")
static cv::Mat panel(bool pin,int count,int result,int target,double progress,bool ready,ControlMode mode,float up){
    BITMAPINFO info{};
    auto& b=info.bmiHeader;
    b.biSize=sizeof(b); b.biWidth=1280;b.biHeight=-800;b.biPlanes=1;b.biBitCount=32;
    void* pixels=nullptr;
    HDC dc=CreateCompatibleDC(nullptr);
    auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    auto old=SelectObject(dc,bitmap);
    SetBkMode(dc,TRANSPARENT);
    SelectObject(dc,GetStockObject(NULL_PEN));
    SelectObject(dc,GetStockObject(DC_BRUSH));
    const auto white=RGB(242,248,255), muted=RGB(163,181,201), mint=RGB(95,235,200), ink=RGB(9,22,36);
    auto box=[&](int x,int y,int w,int h,int r,COLORREF c){
        SetDCBrushColor(dc,c);RoundRect(dc,x,y,x+w,y+h,r*2,r*2);
    };
    auto label=[&](int x,int y,int size,const std::wstring& s,COLORREF color,int weight=500){
        auto font=CreateFontW(-size,0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,
            size>60?L"Segoe UI":L"Microsoft YaHei UI");
        auto prev=SelectObject(dc,font);
        SetTextColor(dc,color);
        RECT rect{x-500,y-80,x+500,y+80};
        DrawTextW(dc,s.c_str(),-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        SelectObject(dc,prev); DeleteObject(font);
    };
    box(0,0,1281,801,0,ink);
    box(44,34,44,44,22,mint);box(54,44,24,24,12,ink);box(61,51,10,10,5,mint);
    label(166,54,27,L"凝视密码",white,700);
    label(315,56,18,pin?L"密码输入":L"自由练习",mint);
    if(pin){
        for(int i=0;i<4;i++) box(576+i*37,47,18,18,9,i<count?mint:RGB(60,80,101));
    }else label(640,55,21,L"注视数字 0.9 秒即可选中",white);
    label(1000,55,18,mode==ControlMode::EyeOnly?L"纯眼控制":mode==ControlMode::HeadOnly?L"头部控制":L"融合控制",muted);
    box(1090,34,146,44,22,RGB(25,46,61));
    label(1163,55,18,ready?L"追踪正常":L"追踪暂停",ready?mint:RGB(255,191,120));
    for(int i=0;i<9;i++){
        int x=44+i%3*402,y=105+i/3*207;
        bool active=i+1==target && !result;
        box(x,y,388,193,24,active?mint:RGB(27,45,65));
        label(x+194,y+90,92,std::to_wstring(i+1),active?ink:white,600);
        if(active){
            box(x+64,y+164,260,8,4,RGB(60,188,160));
            int w=int(260*std::min(1.0,progress));
            if(w>0)box(x+64,y+164,w,8,4,ink);
        }
    }
    if(result)label(640,756,26,result==1?L"验证通过     R 重新输入":L"密码错误     R 重新输入",result==1?mint:RGB(255,155,135),700);
    else{
        label(284,755,18,L"M  切换练习 / 输入      R  清空      K  标定      H  控制模式",muted);
        if(mode==ControlMode::EyeOnly)label(700,755,18,L"+ / −  上视阈值  "+std::to_wstring(up).substr(0,4),muted);
        label(1064,755,18,L"D  调试      F  全屏      Esc  退出",muted);
    }
    GdiFlush();
    cv::Mat out;
    cv::cvtColor(cv::Mat(800,1280,CV_8UC4,pixels),out,cv::COLOR_BGRA2BGR);
    SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc);
    return out;
}
