#pragma once
#include <algorithm>
struct NineTest {
    int step=0, hits=0, baseline=0, valid=0;
    int order[18]={5,1,9,3,7,2,8,4,6, 3,8,1,6,5,7,2,9,4};
    cv::Point2f centers[10]{};
    bool trained[10]{};
    std::vector<float> xs,ys;
    int votes[10]{};
    double start=-1;
    std::ofstream log;
    static float median(std::vector<float> a){
        std::sort(a.begin(),a.end());
        return a[a.size()/2];
    }
    int nearest(cv::Point2f p){
        double best=1e9; int answer=0;
        for(int i=1;i<=9;i++) if(trained[i]){
            double d=cv::norm(centers[i]-p);
            if(d<best){best=d;answer=i;}
        }
        return answer;
    }
    void update(double now,bool fresh,cv::Point2f p,int original){
        if(step>=18)return;
        if(start<0)start=now;
        double t=now-start;
        if(t<850)return;
        if(fresh){
            xs.push_back(p.x);ys.push_back(p.y);votes[original]++;
        }
        if(t<2200)return;
        int id=order[step], guess=0,old=0;
        cv::Point2f m;
        if(xs.size()>=5){
            m={median(xs),median(ys)};
            if(step<9){centers[id]=m;trained[id]=true;}
            else{
                ++valid;
                guess=nearest(m);
                old=int(std::max_element(votes,votes+10)-votes);
                hits+=guess==id;baseline+=old==id;
            }
        }
        if(log) log<<(step<9?"train":"test")<<','<<id<<','<<xs.size()<<','<<m.x<<','<<m.y<<','<<old<<','<<guess<<std::endl;
        xs.clear();ys.clear();std::fill(votes,votes+10,0);
        ++step;start=now;
    }
    cv::Mat screen(double now,bool fresh){
        if(step==18){
            cv::Mat img(800,1280,CV_8UC3,cv::Scalar(36,22,9));
            auto line=[&](int y,std::string s){cv::putText(img,s,{125,y},cv::FONT_HERSHEY_SIMPLEX,1.25,{200,235,95},2,cv::LINE_AA);};
            line(155,"GAZE TEST   /   09");
            line(270,cv::format("Training points: %d / 9     Valid trials: %d / 9",int(std::count(trained+1,trained+10,true)),valid));
            line(370,cv::format("Original mapping:   %d / 9",baseline));
            line(465,cv::format("9-point mapping:   %d / 9",hits));
            line(630,"Esc   Exit");
            return img;
        }
        auto img=panel(false,0,0,order[step],std::max(0.,(now-start-850)/1350.),fresh,ControlMode::EyeOnly,0.22f);
        cv::rectangle(img,{0,0,1280,98},{36,22,9},cv::FILLED);
        cv::rectangle(img,{0,719,1280,81},{36,22,9},cv::FILLED);
        cv::putText(img,cv::format("%s    %d / 9",step<9?"TRAIN":"TEST",step%9+1),{45,66},0,1.15,{240,240,240},2,cv::LINE_AA);
        cv::putText(img,fresh?"EYES OK":"CHECK EYES",{935,66},0,1,fresh?cv::Scalar(200,235,95):cv::Scalar(90,150,255),2);
        cv::putText(img,"Esc   Exit",{45,770},0,0.8,{198,180,160},2);
        return img;
    }
};
