#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
typedef uint32_t u32;
#define __maybe_unused
#define __iomem
#define BIT(x) (1u<<(x))
#define QSCRATCH_GENERAL_CFG 0x08
#define QSCRATCH_HS_PHY_CTRL 0x10
#define QSCRATCH_SS_PHY_CTRL 0x30
#define PIPE_UTMI_CLK_SEL BIT(0)
#define PIPE3_PHYSTATUS_SW BIT(3)
#define PIPE_UTMI_CLK_DIS BIT(8)
#define UTMI_OTG_VBUS_VALID BIT(20)
#define SW_SESSVLD_SEL BIT(28)
#define LANE0_PWR_PRESENT BIT(24)
#define PWR_EVNT_LPM_IN_L2_MASK BIT(4)
#define PWR_EVNT_LPM_OUT_L2_MASK BIT(5)
enum {USB_DR_MODE_PERIPHERAL=1,USB_DR_MODE_HOST=2,USB_DR_MODE_OTG=3};
struct dwc3_qcom;
struct device {struct dwc3_qcom *data;};
struct dwc3_qcom { struct device *dev; unsigned char *qscratch_base; int **clks; int num_clocks,num_ports,mode; bool is_suspended,pm_suspended; };
static const u32 pwr_evnt_irq_stat_reg[]={0x58,0x1dc,0x228,0x238};
static unsigned char registers[0x400];
static bool machine,property,wakeup;
static int fail_clk,icc_ret,clock_live,clock_calls,disable_calls,icc_calls,delay_calls,reads,writes,irq_disable_calls,log_calls;
static char log_line[1024];
static struct dwc3_qcom *dev_get_drvdata(struct device *d) {return d->data;}
static int of_machine_is_compatible(const char *name) {assert(!strcmp(name,"hisense,hlte730t"));return machine;}
static int device_property_read_bool(struct device *d,const char *name) {(void)d;assert(!strcmp(name,"qcom,select-utmi-as-pipe-clk"));return property;}
static int device_may_wakeup(struct device *d) {(void)d;return wakeup;}
static int dwc3_qcom_is_host(struct dwc3_qcom *q) {return q->mode==USB_DR_MODE_HOST;}
static void dwc3_qcom_disable_interrupts(struct dwc3_qcom *q) {(void)q;irq_disable_calls++;}
static int clk_prepare_enable(int *c) {clock_calls++;if(*c==fail_clk)return -EIO;clock_live++;return 0;}
static void clk_disable_unprepare(int *c) {(void)c;clock_live--;disable_calls++;}
static int dwc3_qcom_interconnect_enable(struct dwc3_qcom *q) {(void)q;assert(clock_live==3);icc_calls++;return icc_ret;}
static u32 readl(const void *p) {assert(clock_live==3);assert((const unsigned char *)p>=registers&&(const unsigned char *)p+4<=registers+sizeof(registers));u32 v;memcpy(&v,p,4);reads++;return v;}
static void writel(u32 value,void *p) {assert(clock_live==3&&icc_calls==1);assert((unsigned char *)p>=registers&&(unsigned char *)p+4<=registers+sizeof(registers));memcpy(p,&value,4);writes++;}
static void usleep_range(unsigned low,unsigned high) {assert(clock_live==3);assert(low==100&&high==1000);delay_calls++;}
static void dev_warn(struct device *d,const char *f,...) {(void)d;(void)f;}
static void dev_info(struct device *d,const char *f,...) {(void)d;va_list ap;va_start(ap,f);vsnprintf(log_line,sizeof(log_line),f,ap);va_end(ap);log_calls++;}
