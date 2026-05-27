#include <M5Unified.h>
#include <Preferences.h>
#include "config.h"
#include <math.h>

// ─────────────────────────────────────────────────────────────
//  全局变量与宏定义
// ─────────────────────────────────────────────────────────────
static Preferences prefs;
static M5Canvas* canvas = nullptr;

// 状态定
enum CockroachState {
    STATE_SCURRYING,
    STATE_STOPPED_TWITCHING,
    STATE_SLIDING,
    STATE_ON_BACK
};

// 蟑螂结构
struct Cockroach {
    float x = 50.0f;
    float y = 50.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float speed = 2.5f;
    float angle = 0.0f;
    float targetAngle = 0.0f;
    float legPhase = 0.0f;
    bool isOnBack = false;
    uint32_t lastFlipTime = 0;
    uint32_t lastDecisionTime = 0;
    CockroachState state = STATE_SCURRYING;
} cockroach;

// 惊吓水波纹特
struct Shockwave {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
    float radius = 0.0f;
    float maxRadius = 80.0f;
} shockwave;

// 待机界面 IMU 历史数据
static float ax_history[40] = {0};
static int ax_history_index = 0;

// 时钟与运行状
static m5::rtc_datetime_t last_rtc;
static bool is_active_session = false;     // 当前是否正在活动小时内）
static uint32_t active_start_time = 0;     // 活动开始的自定义秒数时间戳
static bool force_summon = false;          // 是否是通过双击BtnA强制召唤
static uint32_t force_summon_start = 0;    // 强制召唤的millis时间

// 目标爬出时间（今日）
static uint8_t target_hour = 12;
static uint8_t target_minute = 0;
static bool crawled_today = false;

// 调试与时间校准模
static bool isAdjustingClock = false;
static int adjustingField = 0; // 0: Hour, 1: Minute
static int adjust_hour = 12;
static int adjust_minute = 0;
static uint32_t last_btn_press = 0;
static int click_count = 0;

// 振动控制
void setVibration(uint8_t speed) {
    pinMode(VIBR_PIN, OUTPUT);
    digitalWrite(VIBR_PIN, speed > 0 ? HIGH : LOW);
}

// 辅助工具：将 RTC 时间转换为自 2000 年以来的秒数（用于计算时间差
uint32_t dateTimeToSeconds(const m5::rtc_datetime_t& dt) {
    uint32_t y = dt.date.year - 2000;
    uint32_t m = dt.date.month;
    uint32_t d = dt.date.date;
    
    // 转换为天数（简单且完全对齐的数学计算，避开 timezone 依赖
    uint32_t days = y * 365 + (y / 4);
    const int monthDays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (int i = 1; i < m; i++) {
        days += monthDays[i];
    }
    // 闰年修正
    if (m > 2 && (y % 4 == 0)) days++;
    days += d - 1;
    
    return days * 86400 + dt.time.hours * 3600 + dt.time.minutes * 60 + dt.time.seconds;
}

// 随机数范围辅
float randomFloat(float minVal, float maxVal) {
    return minVal + (float)random(1000) / 1000.0f * (maxVal - minVal);
}

// ─────────────────────────────────────────────────────────────
//  今日定时触发机制
// ─────────────────────────────────────────────────────────────
void checkAndGenerateSchedule(const m5::rtc_datetime_t& dt) {
    int cur_year = dt.date.year;
    int cur_month = dt.date.month;
    int cur_day = dt.date.date;

    int last_y = prefs.getInt("last_y", 0);
    int last_m = prefs.getInt("last_m", 0);
    int last_d = prefs.getInt("last_d", 0);

    // 如果跨天或者没有记录，则生成今天的随机活动时间
    if (cur_year != last_y || cur_month != last_m || cur_day != last_d) {
        target_hour = random(0, 24);
        target_minute = random(0, 60);
        crawled_today = false;

        // 保存今日状
        prefs.putInt("last_y", cur_year);
        prefs.putInt("last_m", cur_month);
        prefs.putInt("last_d", cur_day);
        prefs.putInt("target_h", target_hour);
        prefs.putInt("target_m", target_minute);
        prefs.putBool("crawled", false);
    } else {
        target_hour = prefs.getInt("target_h", 12);
        target_minute = prefs.getInt("target_m", 0);
        crawled_today = prefs.getBool("crawled", false);
    }
}

// ─────────────────────────────────────────────────────────────
//  系统闪烁和故障转场效果（超赞的入侵特效）
// ─────────────────────────────────────────────────────────────
void playGlitchTransition() {
    M5.Speaker.tone(150, 150);
    setVibration(255);
    
    for (int i = 0; i < 15; i++) {
        canvas->fillSprite(TFT_BLACK);
        
        // 随机画水平彩
        if (random(2)) {
            int ry = random(0, SCREEN_H_P);
            int rh = random(5, 25);
            canvas->fillRect(0, ry, SCREEN_W_P, rh, canvas->color565(random(100, 255), 0, 0));
        }
        
        // 绘制警告字样
        if (i % 2 == 0) {
            canvas->setTextColor(TFT_RED);
            canvas->setTextSize(2);
            canvas->drawCenterString("WARNING: INTRUSION", SCREEN_W_P / 2, SCREEN_H_P / 2 - 20);
            canvas->drawCenterString("SYSTEM BREACHED", SCREEN_W_P / 2, SCREEN_H_P / 2 + 10);
        }
        
        // 扬声器杂
        M5.Speaker.tone(random(100, 3000), 20);
        
        canvas->pushSprite(0, 0);
        delay(random(40, 100));
    }
    
    setVibration(0);
    M5.Speaker.stop();
}

// ─────────────────────────────────────────────────────────────
//  骨骼动画：数学几何实时绘制蟑// ─────────────────────────────────────────────────────────────
void drawCockroach() {
    float cosA = cos(cockroach.angle);
    float sinA = sin(cockroach.angle);

    // 旋转坐标系映
    // local coords lambda (lx, ly -> screen gx, gy)


    auto getGlobal = [&](float lx, float ly, float& gx, float& gy) {
        gx = cockroach.x + lx * cosA - ly * sinA;
        gy = cockroach.y + lx * sinA + ly * cosA;
    };

    uint16_t bodyColor = cockroach.isOnBack ? canvas->color565(150, 85, 30) : canvas->color565(75, 32, 5); // 肚皮较浅，背面较
    uint16_t darkHighlight = canvas->color565(40, 15, 0);
    uint16_t legColor = canvas->color565(20, 10, 0);

    // 1. 绘制 6 条腿的骨骼（带关节，行走或挣扎动画）
    // 腿的基部关节坐标（L1, L2, L3 为左；R1, R2, R3 为右
    float legBasesX[] = { -4.0f, -4.0f, -4.0f, 4.0f, 4.0f, 4.0f };
    float legBasesY[] = { -9.0f, -4.0f, 2.0f, -9.0f, -4.0f, 2.0f };
    
    // 步行正弦相位计算 (Tripod Gait 三脚步
    // 组A：L1, R2, L3；组B：R1, L2, R3
    for (int i = 0; i < 6; i++) {
        float bx = legBasesX[i];
        float by = legBasesY[i];
        float tx, ty; // 腿尖本地坐标
        
        // 基础默认腿尖位置
        float defTx = (i < 3) ? -15.0f : 15.0f;
        float defTy = by;
        if (i == 0 || i == 3) defTy -= 5.0f; // 前腿前伸
        if (i == 2 || i == 5) defTy += 5.0f; // 后腿后伸

        if (cockroach.isOnBack) {
            // 四脚朝天挣扎：极速随机乱
            float wigglePhase = millis() * 0.05f + i * 2.0f;
            tx = defTx * 0.7f + 6.0f * sin(wigglePhase);
            ty = defTy + 6.0f * cos(wigglePhase * 0.8f);
        } else if (cockroach.state == STATE_SLIDING) {
            // 下滑挣扎
            float wigglePhase = millis() * 0.08f + i * 1.5f;
            tx = defTx * 0.9f + 4.0f * sin(wigglePhase);
            ty = defTy + 4.0f * cos(wigglePhase);
        } else if (cockroach.speed > 0.1f) {
            // 正常行走
            float phase = (i == 0 || i == 2 || i == 4) ? cockroach.legPhase : (cockroach.legPhase + PI);
            tx = defTx + 3.5f * sin(phase);
            ty = defTy + 3.5f * cos(phase);
        } else {
            // 停下
            tx = defTx;
            ty = defTy;
        }

        // 弯曲关节（膝盖关节）
        float kx = (bx + tx) / 2.0f + ((i < 3) ? -3.0f : 3.0f);
        float ky = (by + ty) / 2.0f - 2.0f;

        // 绘制腿的两段骨骼
        float gbx, gby, gkx, gky, gtx, gty;
        getGlobal(bx, by, gbx, gby);
        getGlobal(kx, ky, gkx, gky);
        getGlobal(tx, ty, gtx, gty);
        
        canvas->drawLine(gbx, gby, gkx, gky, legColor);
        canvas->drawLine(gkx, gky, gtx, gty, legColor);
        canvas->drawCircle(gtx, gty, 1, legColor); // 爪尖
    }

    // 2. 绘制触角 (Antennae，随行走左右摇曳)
    float antLeftTipX, antLeftTipY, antRightTipX, antRightTipY;
    float antPhase = millis() * 0.005f;
    antLeftTipX = -18.0f + 4.0f * sin(antPhase * 0.7f);
    antLeftTipY = -25.0f + 3.0f * cos(antPhase * 0.8f);
    antRightTipX = 18.0f + 4.0f * cos(antPhase * 0.9f);
    antRightTipY = -25.0f + 3.0f * sin(antPhase * 0.7f);

    float gHeadX, gHeadY, gLAntX, gLAntY, gRAntX, gRAntY;
    getGlobal(-1.0f, -14.0f, gHeadX, gHeadY);
    getGlobal(antLeftTipX, antLeftTipY, gLAntX, gLAntY);
    getGlobal(antRightTipX, antRightTipY, gRAntX, gRAntY);
    
    // 绘制两条触须
    canvas->drawLine(gHeadX, gHeadY, gLAntX, gLAntY, legColor);
    canvas->drawLine(gHeadX + 2 * cosA, gHeadY + 2 * sinA, gRAntX, gRAntY, legColor);

    // 3. 绘制蟑螂身体 (腹部、胸部、头部串联椭
    // 腹部节段式（分段感，极其 creepy
    float segsY[] = { 10.0f, 6.0f, 1.0f, -4.0f };
    float segsR[] = { 3.8f, 5.2f, 5.8f, 5.2f };
    for (int i = 0; i < 4; i++) {
        float gx, gy;
        getGlobal(0, segsY[i], gx, gy);
        canvas->fillCircle(gx, gy, segsR[i], bodyColor);
        canvas->drawCircle(gx, gy, segsR[i], darkHighlight);
    }
    
    // 绘制腹部中间脉络（背甲中线）
    if (!cockroach.isOnBack) {
        float gTailX, gTailY, gThoraxBottomX, gThoraxBottomY;
        getGlobal(0, 13.0f, gTailX, gTailY);
        getGlobal(0, -6.0f, gThoraxBottomX, gThoraxBottomY);
        canvas->drawLine(gTailX, gTailY, gThoraxBottomX, gThoraxBottomY, darkHighlight);
    }

    // 胸部 (Thorax)
    float gThoraxX, gThoraxY;
    getGlobal(0, -9.0f, gThoraxX, gThoraxY);
    canvas->fillCircle(gThoraxX, gThoraxY, 4.8f, bodyColor);
    canvas->drawCircle(gThoraxX, gThoraxY, 4.8f, darkHighlight);

    // 头部 (Head)
    getGlobal(0, -14.0f, gHeadX, gHeadY);
    canvas->fillCircle(gHeadX, gHeadY, 2.8f, bodyColor);
    canvas->drawCircle(gHeadX, gHeadY, 2.8f, darkHighlight);

    // 细节点缀：复(Eyes)
    float gLEyeX, gLEyeY, gREyeX, gREyeY;
    getGlobal(-1.5f, -15.0f, gLEyeX, gLEyeY);
    getGlobal(1.5f, -15.0f, gREyeX, gREyeY);
    canvas->fillCircle(gLEyeX, gLEyeY, 0.8f, TFT_BLACK);
    canvas->fillCircle(gREyeX, gREyeY, 0.8f, TFT_BLACK);
}

// ─────────────────────────────────────────────────────────────
//  极具科技感的精美待机仪表(Dashboard)
// ─────────────────────────────────────────────────────────────
void drawDashboard(const m5::rtc_datetime_t& dt) {
    // 1. 背景微弱网格(增加科技工业
    for (int x = 0; x < SCREEN_W_P; x += 15) {
        canvas->drawLine(x, 0, x, SCREEN_H_P, canvas->color565(12, 12, 15));
    }
    for (int y = 0; y < SCREEN_H_P; y += 15) {
        canvas->drawLine(0, y, SCREEN_W_P, y, canvas->color565(12, 12, 15));
    }

    // 2. 状态标题栏
    canvas->fillRect(5, 5, SCREEN_W_P - 10, 16, canvas->color565(20, 20, 25));
    canvas->drawRect(5, 5, SCREEN_W_P - 10, 16, canvas->color565(40, 40, 50));
    canvas->setTextColor(0x00FFE0);
    canvas->setTextSize(1);
    canvas->drawString("SYSTEM TELEMETRY", 10, 9);

    // 电池电量百分
    int bat = M5.Power.getBatteryLevel();
    char batStr[16];
    snprintf(batStr, sizeof(batStr), "BAT:%3d%%", bat);
    canvas->drawString(batStr, SCREEN_W_P - 55, 9);

    // 3. 巨无霸精美数字时
    canvas->setTextColor(TFT_WHITE);
    canvas->setTextSize(3);
    char timeStr[10];
    
    // 如果在时间校准模式下，闪烁对应的数
    bool flashState = (millis() % 600) < 300;
    
    if (isAdjustingClock) {
        // 校准模式闪烁
        char hPart[3];
        char mPart[3];
        if (adjustingField == 0 && flashState) {
            strcpy(hPart, "  ");
        } else {
            sprintf(hPart, "%02d", adjust_hour);
        }
        if (adjustingField == 1 && flashState) {
            strcpy(mPart, "  ");
        } else {
            sprintf(mPart, "%02d", adjust_minute);
        }
        char adjStr[16];
        snprintf(adjStr, sizeof(adjStr), "%s:%s", hPart, mPart);
        canvas->drawString(adjStr, 20, 40);
        
        canvas->setTextColor(TFT_YELLOW);
        canvas->setTextSize(1);
        canvas->drawCenterString("BTN A: SET | LONG BTN: NEXT", SCREEN_W_P / 2, 70);
    } else {
        // 正常时间显示
        sprintf(timeStr, "%02d:%02d", dt.time.hours, dt.time.minutes);
        canvas->drawString(timeStr, 22, 35);
        // 秒数显示
        canvas->setTextSize(1.5);
        canvas->setTextColor(0x00FFE0);
        char secStr[16];
        snprintf(secStr, sizeof(secStr), ":%02d", dt.time.seconds);
        canvas->drawString(secStr, 102, 47);
    }

    // 4. 日期面板
    canvas->setTextColor(canvas->color565(150, 150, 170));
    canvas->setTextSize(1);
    const char* wdStr[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    char dateStr[32];
    int wd = dt.date.weekDay;
    if (wd < 0 || wd > 6) {
        wd = 0;
    }
    snprintf(dateStr, sizeof(dateStr), "%04d-%02d-%02d %s", dt.date.year, dt.date.month, dt.date.date, wdStr[wd]);
    canvas->drawString(dateStr, 15, 82);

    // 5. 生物防御安全面板 (Capsule Style Indicator)
    if (is_active_session) {
        canvas->fillRoundRect(10, 102, SCREEN_W_P - 20, 20, 4, canvas->color565(80, 0, 0));
        canvas->drawRoundRect(10, 102, SCREEN_W_P - 20, 20, 4, TFT_RED);
        canvas->setTextColor(TFT_RED);
        // 呼吸效果红色闪烁
        float flashVal = sin(millis() * 0.008f) * 0.5f + 0.5f;
        uint16_t flashColor = canvas->color565(120 + 135 * flashVal, 0, 0);
        canvas->drawRoundRect(11, 103, SCREEN_W_P - 22, 18, 4, flashColor);
        canvas->drawCenterString("!!! BIO-CONTROLS FAIL !!!", SCREEN_W_P / 2, 108);
    } else {
        canvas->fillRoundRect(10, 102, SCREEN_W_P - 20, 20, 4, canvas->color565(0, 35, 15));
        canvas->drawRoundRect(10, 102, SCREEN_W_P - 20, 20, 4, canvas->color565(0, 200, 80));
        canvas->setTextColor(canvas->color565(0, 255, 100));
        canvas->drawCenterString("BIO-STATUS: SECURE", SCREEN_W_P / 2, 108);
    }

    // 6. 下方科技雷达/IMU波动曲线折线
    canvas->drawRect(8, 145, SCREEN_W_P - 16, 85, canvas->color565(30, 30, 40));
    canvas->drawLine(8, 187, SCREEN_W_P - 8, 187, canvas->color565(40, 40, 50)); // 中线
    
    canvas->setTextColor(canvas->color565(100, 100, 120));
    canvas->drawString("IMU MONITOR (G)", 14, 150);

    // 绘制滚动折线
    for (int i = 0; i < 39; i++) {
        int x1 = 12 + i * 2.85;
        int y1 = 187 + ax_history[i] * 12.0f;
        int x2 = 12 + (i + 1) * 2.85;
        int y2 = 187 + ax_history[i + 1] * 12.0f;
        
        // 限制在波动图区域
        y1 = constrain(y1, 158, 226);
        y2 = constrain(y2, 158, 226);
        canvas->drawLine(x1, y1, x2, y2, 0x00FFE0);
    }

    // 今日预定时间小标，暗示蟑螂什么时候来
    if (!is_active_session && !isAdjustingClock) {
        canvas->setTextColor(canvas->color565(80, 80, 90));
        char nextStr[32];
        snprintf(nextStr, sizeof(nextStr), "Next Scan %02d:%02d", target_hour, target_minute);
        canvas->drawString(nextStr, 25, 233);
    }
}

// ─────────────────────────────────────────────────────────────
//  蟑螂物理仿真及行为状态机
// ─────────────────────────────────────────────────────────────
void updateCockroachPhysics(float ax, float ay) {
    uint32_t now = millis();
    if (cockroach.isOnBack) {
        // 四脚朝天状态：无法移动，等待自行翻
        cockroach.speed = 0.0f;
        cockroach.vx = 0.0f;
        cockroach.vy = 0.0f;
        
        // 挣扎微振
        if (random(8) == 0) {
            setVibration(80);
            delay(10);
            setVibration(0);
        }

        // 四秒后自动翻
        if (millis() - cockroach.lastFlipTime > 4000) {
            cockroach.isOnBack = false;
            cockroach.state = STATE_SCURRYING;
            cockroach.angle = randomFloat(-PI, PI);
            cockroach.targetAngle = cockroach.angle;
            cockroach.speed = 4.5f; // 翻身后加速跑开
            cockroach.lastDecisionTime = millis();
            
            // 翻身特效：强烈大振与翻身提示
            M5.Speaker.tone(800, 150);
            setVibration(255);
            delay(80);
            setVibration(0);
        }
        return;
    }

    // 检查是否有重力下滑 (倾斜感应)
    float tiltForce = sqrt(ax * ax + ay * ay);
    if (tiltForce > 0.45f) {
        // 重力倾斜过大，蟑螂开始下滑，失去抓地力！
        cockroach.state = STATE_SLIDING;
        
        // 滑动物理移动（ax决定左右，ay决定上下
        // 乘数调整下滑流畅感，配合阻力
        cockroach.vx = cockroach.vx * 0.8f + ax * 1.5f;
        cockroach.vy = cockroach.vy * 0.8f - ay * 1.5f; // 加速度Y正值朝向前，但倾斜下拉时屏幕坐标系Y是增
        
        // 下滑时，蟑螂竭尽全力试图面向“上方”（逆重力）爬行
        cockroach.targetAngle = atan2(ay, -ax);
        
        // 滑下时疯狂倒腾爪子，马达持续产生静电摩擦震
        cockroach.legPhase += 0.5f;
        if (random(4) == 0) {
            setVibration(random(80, 150));
            M5.Speaker.tone(random(5000, 8000), 2);
        } else {
            setVibration(0);
        }
    } else {
        // 正常抓壁爬行状
        if (cockroach.state == STATE_SLIDING) {
            // 从下滑恢
            cockroach.state = STATE_SCURRYING;
            cockroach.speed = 2.0f;
            cockroach.lastDecisionTime = millis();
            setVibration(0);
        }

        // 状态决
        uint32_t now = millis();
        if (cockroach.state == STATE_SCURRYING) {
            // 疾驰行走
            cockroach.vx = cos(cockroach.angle) * cockroach.speed;
            cockroach.vy = sin(cockroach.angle) * cockroach.speed;
            cockroach.legPhase += cockroach.speed * 0.18f;

            // 极高细节：走路时发出爪子刮擦
            if (random(20) == 0) {
                M5.Speaker.tone(random(6500, 9500), 3);
            }
            // 疾驰时身体产生微小肌肉震动反
            if (random(15) == 0) {
                setVibration(50);
            } else {
                setVibration(0);
            }

            // 到时间重新抉
            if (now - cockroach.lastDecisionTime > random(1200, 2800)) {
                if (random(10) < 3) {
                    // 30% 几率停下探头探脑
                    cockroach.state = STATE_STOPPED_TWITCHING;
                    cockroach.speed = 0.0f;
                } else {
                    // 70% 重新选目标偏航角与速度
                    cockroach.targetAngle = randomFloat(-PI, PI);
                    cockroach.speed = randomFloat(1.6f, 3.8f);
                }
                cockroach.lastDecisionTime = now;
            }
        } 
        else if (cockroach.state == STATE_STOPPED_TWITCHING) {
            // 停下，仅触角抖动，速度
            cockroach.vx = 0.0f;
            cockroach.vy = 0.0f;
            setVibration(0);

            if (now - cockroach.lastDecisionTime > random(600, 1600)) {
                // 结束停顿，继续跑
                cockroach.state = STATE_SCURRYING;
                cockroach.targetAngle = randomFloat(-PI, PI);
                cockroach.speed = randomFloat(2.0f, 4.0f);
                cockroach.lastDecisionTime = now;
            }
        }
    }

    // 位置积分更新
    cockroach.x += cockroach.vx;
    cockroach.y += cockroach.vy;

    // 偏航角平滑插值（让转弯显得极其流畅和真实，而不是瞬间生硬地转过去）
    float angleDiff = cockroach.targetAngle - cockroach.angle;
    while (angleDiff < -PI) angleDiff += 2.0f * PI;
    while (angleDiff > PI) angleDiff -= 2.0f * PI;
    cockroach.angle += angleDiff * 0.16f;

    // 屏幕边缘物理碰撞检测（带反弹）
    bool collided = false;
    float border = 10.0f;
    if (cockroach.x < border) {
        cockroach.x = border;
        collided = true;
    } else if (cockroach.x > SCREEN_W_P - border) {
        cockroach.x = SCREEN_W_P - border;
        collided = true;
    }
    
    if (cockroach.y < border) {
        cockroach.y = border;
        collided = true;
    } else if (cockroach.y > SCREEN_H_P - border) {
        cockroach.y = SCREEN_H_P - border;
        collided = true;
    }

    // 碰撞发生时：立刻反向并慌乱疾
    if (collided && !cockroach.isOnBack) {
        float centerDx = SCREEN_W_P / 2.0f - cockroach.x;
        float centerDy = SCREEN_H_P / 2.0f - cockroach.y;
        cockroach.targetAngle = atan2(centerDy, centerDx) + randomFloat(-0.5f, 0.5f);
        cockroach.angle = cockroach.targetAngle; // 瞬间转头
        cockroach.speed = randomFloat(3.0f, 4.2f);
        cockroach.state = STATE_SCURRYING;
        cockroach.lastDecisionTime = now;
        
        // 撞墙微振
        setVibration(100);
        delay(15);
        setVibration(0);
    }
}

// ─────────────────────────────────────────────────────────────
//  系统 Setup 初始// ─────────────────────────────────────────────────────────────
void setup() {
    Serial.begin(115200);
    delay(100);
    Serial.println("\n[System] Starting setup...");
    
    auto cfg = M5.config();
    M5.begin(cfg);
    Serial.println("[System] M5Unified initialized.");
    Serial.printf("[System] Board Type Detected: %d\n", (int)M5.getBoard());
    Serial.printf("[System] Physical Display Resolution: %dx%d\n", M5.Display.width(), M5.Display.height());

    // 初始化屏幕与画布大小 (竖屏 135x240)
    M5.Display.setRotation(0);
    M5.Display.setBrightness(255); // 测试使用最高背光亮度
    M5.Display.fillScreen(TFT_RED); // 测试直接在物理屏幕绘制红色
    Serial.println("[System] Testing physical display with RED screen...");
    delay(2000); // 延时两秒以便肉眼观察
    M5.Display.fillScreen(TFT_BLACK);

    // 必须 M5.begin() 之后才构造 M5Canvas，否则 M5.Display panel 尚未初始化
    // 全局构造时 M5.Display 内部 write_conv.bits 为垃圾值会触发 create_palette 空指针崩溃
    canvas = new M5Canvas(&M5.Display);
    if (!canvas->createSprite(SCREEN_W_P, SCREEN_H_P)) {
        Serial.println("[ERROR] canvas->createSprite FAILED - Out of memory!");
    } else {
        Serial.println("[System] Canvas created OK.");
    }
    
    // 初始化扬声器与音
    M5.Speaker.begin();
    M5.Speaker.setVolume(SYSTEM_VOLUME);
    
    // 初始IMU 陀螺仪 (M5.begin() 已自动初始化，无需重复调用以防 I2C 重复初始化崩
    
    // 初始NVS 持久化参
    prefs.begin("cockroach_pref", false);
    
    // 设置马达引脚
    pinMode(VIBR_PIN, OUTPUT);
    setVibration(0);
    
    // 初始化随机数种子
    randomSeed(analogRead(1) + micros());
    
    // RTC 获取初始时间并设置计
    auto dt = M5.Rtc.getDateTime();
    checkAndGenerateSchedule(dt);
    last_rtc = dt;

    // 清零 IMU 历史
    for (int i = 0; i < 40; i++) {
        ax_history[i] = 0.0f;
    }

    // 双重保险：在 setup() 最末端，当 Speaker、Prefs 等所有设备完全初始化后重新设置并应用背光，防止被其它外设 PWM 初始化冲突覆盖
    M5.Display.setBrightness(SYSTEM_BRIGHTNESS);

    // 硬件级强制拉高：直接配置背光控制引脚 GPIO 38 为高电平，确保物理背光光源被强制开启
    pinMode(38, OUTPUT);
    digitalWrite(38, HIGH);
}

// ─────────────────────────────────────────────────────────────
//  loop 循环
// ─────────────────────────────────────────────────────────────
void loop() {
    M5.update();
    
    // 1. 每帧获取当前 RTC 日期与时
    auto dt = M5.Rtc.getDateTime();
    
    // 如果检测到日期跨天，重新生成今日随机活动目
    if (dt.date.date != last_rtc.date.date || dt.date.month != last_rtc.date.month) {
        checkAndGenerateSchedule(dt);
    }
    last_rtc = dt;

    static uint32_t last_print = 0;
    if (millis() - last_print > 1000) {
        last_print = millis();
        Serial.printf("[Loop] Time: %02d:%02d:%02d, Session: %s, Adjusting: %s, Summon: %s, Cockroach: (%d, %d)\n",
            dt.time.hours, dt.time.minutes, dt.time.seconds,
            is_active_session ? "ACTIVE" : "SLEEPING",
            isAdjustingClock ? "YES" : "NO",
            force_summon ? "FORCE" : "RTC",
            (int)cockroach.x, (int)cockroach.y);
    }
    // 2. 检测按键，检测双击、单击与长按交互
    // 按钮手写双击检测机
    if (M5.BtnA.wasPressed()) {
        uint32_t now = millis();
        if (now - last_btn_press < 380) {
            click_count++;
        } else {
            click_count = 1;
        }
        last_btn_press = now;
        
        // 【双击】：强制召唤 / 收回蟑螂 (演示测试神器)
        if (click_count == 2) {
            click_count = 0;
            if (is_active_session) {
                // 如果目前是活动期间，双击强制退
                is_active_session = false;
                force_summon = false;
                setVibration(0);
                M5.Speaker.tone(400, 300);
            } else {
                // 双击开机召唤！
                playGlitchTransition();
                is_active_session = true;
                force_summon = true;
                force_summon_start = millis();
                
                // 蟑螂从屏幕顶部随机边缘爬出来
                cockroach.x = random(20, SCREEN_W_P - 20);
                cockroach.y = 5.0f;
                cockroach.angle = PI / 2.0f;
                cockroach.targetAngle = PI / 2.0f;
                cockroach.state = STATE_SCURRYING;
                cockroach.isOnBack = false;
                cockroach.speed = 3.5f;
                cockroach.lastDecisionTime = millis();
            }
        }
    }

    // 长按检测机制（如果在非活动状态下，长BtnA 大于 1.5s，进切换时间微调
    if (!is_active_session) {
        if (M5.BtnA.pressedFor(1500)) {
            if (!isAdjustingClock) {
                // 进入时间调整模式
                isAdjustingClock = true;
                adjustingField = 0; // 0: Hour
                adjust_hour = dt.time.hours;
                adjust_minute = dt.time.minutes;
                M5.Speaker.tone(1500, 80);
                delay(300); // 防抖
            } else {
                // 长按切换字段或确认保
                if (adjustingField == 0) {
                    adjustingField = 1; // 切换至调Minute
                    M5.Speaker.tone(1800, 80);
                    delay(300);
                } else {
                    // 保存新时间回硬件 RTC
                    dt.time.hours = adjust_hour;
                    dt.time.minutes = adjust_minute;
                    dt.time.seconds = 0;
                    M5.Rtc.setDateTime(dt);
                    
                    isAdjustingClock = false;
                    M5.Speaker.tone(2000, 250);
                    delay(300);
                    
                    // 重新检测生成今天的爬出时间
                    checkAndGenerateSchedule(dt);
                }
            }
        }
        
        // 单击：用于调整当前字段的(+1)
        if (isAdjustingClock && M5.BtnA.wasPressed() && click_count == 1) {
            if (adjustingField == 0) {
                adjust_hour = (adjust_hour + 1) % 24;
            } else {
                adjust_minute = (adjust_minute + 1) % 60;
            }
            M5.Speaker.tone(1000, 30);
        }
    }

    // 蟑螂受惊吓：如果在活动期间，【单击】BtnA 会让蟑螂瞬间在物理上向背离底部按钮的方向吓跑
    if (is_active_session && M5.BtnA.wasPressed() && click_count == 1 && !cockroach.isOnBack) {
        shockwave.active = true;
        shockwave.x = SCREEN_W_P / 2.0f;
        shockwave.y = SCREEN_H_P; // 按钮虚拟位置在底
        shockwave.radius = 0.0f;
        
        // 计算受惊朝向（反向逃跑
        float dx = cockroach.x - SCREEN_W_P / 2.0f;
        float dy = cockroach.y - SCREEN_H_P;
        
        cockroach.targetAngle = atan2(dy, dx) + randomFloat(-0.4f, 0.4f);
        cockroach.angle = cockroach.targetAngle;
        cockroach.speed = 5.2f; // 急速奔跑速度
        cockroach.state = STATE_SCURRYING;
        cockroach.lastDecisionTime = millis() + 1800; // 1.8秒内先专心逃跑，不胡乱做决
        
        // 播放尖锐受惊音响和强烈惊叫微
        M5.Speaker.tone(2800, 100);
        setVibration(250);
        delay(40);
        setVibration(0);
    }

    // 3. 时间触发状态判
    // 检测是否到达今日定时点，定时点每天随机发生一小时
    if (!isAdjustingClock && !is_active_session && !crawled_today) {
        if (dt.time.hours == target_hour && dt.time.minutes >= target_minute) {
            // 叮！时间到了！随机爬出大作战开幕！
            playGlitchTransition();
            is_active_session = true;
            force_summon = false;
            crawled_today = true;
            prefs.putBool("crawled", true);
            
            // 自定义秒数时间戳，标志开始时
            active_start_time = dateTimeToSeconds(dt);
            
            // 蟑螂从底部边缘缓缓爬入屏
            cockroach.x = random(20, SCREEN_W_P - 20);
            cockroach.y = SCREEN_H_P - 5.0f;
            cockroach.angle = -PI / 2.0f;
            cockroach.targetAngle = -PI / 2.0f;
            cockroach.state = STATE_SCURRYING;
            cockroach.isOnBack = false;
            cockroach.speed = 2.4f;
            cockroach.lastDecisionTime = millis();
        }
    }

    // 4. 定时活动会话时长校验 (1小时后自动撤退)
    if (is_active_session) {
        if (force_summon) {
            // 双击召唤：维分钟 (300
            if (millis() - force_summon_start > 300000) {
                is_active_session = false;
                force_summon = false;
            }
        } else {
            // 每日定时召唤：维持一小时 (3600
            uint32_t currentSecs = dateTimeToSeconds(dt);
            if (currentSecs - active_start_time > 3600) {
                // 时间到了，撤退！让蟑螂爬出最近的屏幕边缘即可消失
                is_active_session = false;
            }
        }
    }

    // 5. IMU 数据采集、滤波及手势事件交互（剧烈摇晃跌倒）
    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    if (M5.Imu.update()) {
        auto data = M5.Imu.getImuData();
        ax = data.accel.x;
        ay = data.accel.y;
        az = data.accel.z;
    }

    // 储存滤波历史数据绘制波动
    ax_history[ax_history_index] = ax;
    ax_history_index = (ax_history_index + 1) % 40;

    // 晃动检测（加速度突变差值积分，用于把蟑螂震倒）
    static float prev_ax = 0, prev_ay = 0, prev_az = 0;
    float delta_accel = sqrt(pow(ax - prev_ax, 2) + pow(ay - prev_ay, 2) + pow(az - prev_az, 2));
    prev_ax = ax; prev_ay = ay; prev_az = az;

    if (is_active_session && delta_accel > 2.8f && !cockroach.isOnBack) {
        // 翻车！剧烈摇晃使蟑螂摔个“四脚朝天”！
        cockroach.isOnBack = true;
        cockroach.state = STATE_ON_BACK;
        cockroach.lastFlipTime = millis();
        
        // 惨叫声效与强烈撞击振
        M5.Speaker.tone(120, 250);
        setVibration(255);
        delay(60);
        setVibration(0);
    }

    // 6. 核心更新与绘制过
    canvas->fillSprite(TFT_BLACK);
    
    // 绘制科技感仪表盘 (作为底层)
    drawDashboard(dt);

    if (is_active_session) {
        // 更新蟑螂的物理参数（传回加速度计重力方向）
        updateCockroachPhysics(ax, ay);

        // 如果触发了惊叫冲击波，进行动画扩散绘
        if (shockwave.active) {
            canvas->drawCircle(shockwave.x, shockwave.y, (int)shockwave.radius, TFT_RED);
            canvas->drawCircle(shockwave.x, shockwave.y, (int)shockwave.radius - 2, 0x00FFE0);
            shockwave.radius += 4.5f;
            if (shockwave.radius > shockwave.maxRadius) {
                shockwave.active = false;
            }
        }

        // 绘制爬在仪表盘上方的蟑螂 (高科技感仪表盘作为基底，蟑螂覆盖其上，视觉冲击极大)
        drawCockroach();
    } else {
        // 熄灭马达
        setVibration(0);
    }

    // 推送画布画面，彻底防抖、防闪烁
    canvas->pushSprite(0, 0);
    delay(16); // 锁定60 帧极度流畅渲

}
