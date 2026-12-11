#include "fixture-support.h"
static inline void dwc3_qcom_setbits(void __iomem *base, u32 offset, u32 val)
{
	u32 reg;

	reg = readl(base + offset);
	reg |= val;
	writel(reg, base + offset);

	/* ensure that above write is through */
	readl(base + offset);
}
static inline void dwc3_qcom_clrbits(void __iomem *base, u32 offset, u32 val)
{
	u32 reg;

	reg = readl(base + offset);
	reg &= ~val;
	writel(reg, base + offset);

	/* ensure that above write is through */
	readl(base + offset);
}
static void dwc3_qcom_vbus_override_enable(struct dwc3_qcom *qcom, bool enable)
{
	if (enable) {
		dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_SS_PHY_CTRL,
				  LANE0_PWR_PRESENT);
		dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_HS_PHY_CTRL,
				  UTMI_OTG_VBUS_VALID | SW_SESSVLD_SEL);
	} else {
		dwc3_qcom_clrbits(qcom->qscratch_base, QSCRATCH_SS_PHY_CTRL,
				  LANE0_PWR_PRESENT);
		dwc3_qcom_clrbits(qcom->qscratch_base, QSCRATCH_HS_PHY_CTRL,
				  UTMI_OTG_VBUS_VALID | SW_SESSVLD_SEL);
	}
}
static void dwc3_qcom_select_utmi_clk(struct dwc3_qcom *qcom)
{
	/* Configure dwc3 to use UTMI clock as PIPE clock not present */
	dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_GENERAL_CFG,
			  PIPE_UTMI_CLK_DIS);

	usleep_range(100, 1000);

	dwc3_qcom_setbits(qcom->qscratch_base, QSCRATCH_GENERAL_CFG,
			  PIPE_UTMI_CLK_SEL | PIPE3_PHYSTATUS_SW);

	usleep_range(100, 1000);

	dwc3_qcom_clrbits(qcom->qscratch_base, QSCRATCH_GENERAL_CFG,
			  PIPE_UTMI_CLK_DIS);
}
static int dwc3_qcom_resume(struct dwc3_qcom *qcom, bool wakeup)
{
	int ret;
	int i;

	if (!qcom->is_suspended)
		return 0;

	if (dwc3_qcom_is_host(qcom) && wakeup)
		dwc3_qcom_disable_interrupts(qcom);

	for (i = 0; i < qcom->num_clocks; i++) {
		ret = clk_prepare_enable(qcom->clks[i]);
		if (ret < 0) {
			while (--i >= 0)
				clk_disable_unprepare(qcom->clks[i]);
			return ret;
		}
	}

	ret = dwc3_qcom_interconnect_enable(qcom);
	if (ret)
		dev_warn(qcom->dev, "failed to enable interconnect: %d\n", ret);

	/* Clear existing events from PHY related to L2 in/out */
	for (i = 0; i < qcom->num_ports; i++) {
		dwc3_qcom_setbits(qcom->qscratch_base,
				  pwr_evnt_irq_stat_reg[i],
				  PWR_EVNT_LPM_IN_L2_MASK | PWR_EVNT_LPM_OUT_L2_MASK);
	}

	qcom->is_suspended = false;

	return 0;
}
static int __maybe_unused dwc3_qcom_pm_resume(struct device *dev)
{
	struct dwc3_qcom *qcom = dev_get_drvdata(dev);
	bool wakeup = device_may_wakeup(dev);
	bool restore_context = qcom->pm_suspended && qcom->is_suspended &&
		of_machine_is_compatible("hisense,hlte730t") &&
		device_property_read_bool(dev, "qcom,select-utmi-as-pipe-clk") &&
		qcom->mode == USB_DR_MODE_PERIPHERAL;
	int ret;

	ret = dwc3_qcom_resume(qcom, wakeup);
	if (ret)
		return ret;

	if (restore_context) {
		u32 general, hs, ss;

		/*
		 * A6L has only the HS PHY. Restore the same QSCRATCH choices
		 * made at probe after system power-domain suspend, before the
		 * child starts EP0. Do not alter runtime or host resume.
		 */
		general = readl(qcom->qscratch_base + QSCRATCH_GENERAL_CFG);
		hs = readl(qcom->qscratch_base + QSCRATCH_HS_PHY_CTRL);
		ss = readl(qcom->qscratch_base + QSCRATCH_SS_PHY_CTRL);
		dwc3_qcom_select_utmi_clk(qcom);
		dwc3_qcom_vbus_override_enable(qcom, true);
		dev_info(dev, "A6L QSCRATCH restore general=%08x->%08x hs=%08x->%08x ss=%08x->%08x\n",
			 general, readl(qcom->qscratch_base + QSCRATCH_GENERAL_CFG),
			 hs, readl(qcom->qscratch_base + QSCRATCH_HS_PHY_CTRL),
			 ss, readl(qcom->qscratch_base + QSCRATCH_SS_PHY_CTRL));
	}

	qcom->pm_suspended = false;

	return 0;
}
static unsigned checks;
#define CHECK(x) do {checks++;if(!(x)){fprintf(stderr,"FAIL line%d %s\n",__LINE__,#x);return 1;}} while(0)
static int clock_ids[]={0,1,2};static int *clock_ptrs[]={&clock_ids[0],&clock_ids[1],&clock_ids[2]};
static void put(unsigned off,u32 v){memcpy(registers+off,&v,4);}
static u32 get(unsigned off){u32 v;memcpy(&v,registers+off,4);return v;}
static void reset(struct dwc3_qcom *q,struct device *d){
 memset(q,0,sizeof(*q));memset(registers,0,sizeof(registers));d->data=q;q->dev=d;q->qscratch_base=registers;q->clks=clock_ptrs;q->num_clocks=3;q->num_ports=1;q->mode=USB_DR_MODE_PERIPHERAL;q->is_suspended=q->pm_suspended=true;
 machine=property=true;wakeup=false;fail_clk=-1;icc_ret=clock_live=clock_calls=disable_calls=icc_calls=delay_calls=reads=writes=irq_disable_calls=log_calls=0;log_line[0]=0;
 put(QSCRATCH_GENERAL_CFG,0x4000);put(QSCRATCH_HS_PHY_CTRL,0x4);put(QSCRATCH_SS_PHY_CTRL,0x2);
}
int main(int argc,char **argv){
 struct dwc3_qcom q;struct device d;bool baseline=argc>1&&!strcmp(argv[1],"baseline");
 reset(&q,&d);CHECK(dwc3_qcom_pm_resume(&d)==0);
 if(baseline){CHECK(get(QSCRATCH_GENERAL_CFG)==0x4000);CHECK(get(QSCRATCH_HS_PHY_CTRL)==0x4);CHECK(log_calls==0);puts("BASELINE: successful resume does not restore lost probe-only context");return 0;}
 CHECK(get(QSCRATCH_GENERAL_CFG)==(0x4000|PIPE_UTMI_CLK_SEL|PIPE3_PHYSTATUS_SW));CHECK(!(get(QSCRATCH_GENERAL_CFG)&PIPE_UTMI_CLK_DIS));
 CHECK(get(QSCRATCH_HS_PHY_CTRL)==(0x4|UTMI_OTG_VBUS_VALID|SW_SESSVLD_SEL));CHECK(get(QSCRATCH_SS_PHY_CTRL)==(0x2|LANE0_PWR_PRESENT));
 CHECK(clock_calls==3&&clock_live==3&&icc_calls==1&&delay_calls==2&&log_calls==1);CHECK(!q.is_suspended&&!q.pm_suspended);
 CHECK(strstr(log_line,"general=00004000->00004009"));CHECK(strstr(log_line,"hs=00000004->10100004"));CHECK(strstr(log_line,"ss=00000002->01000002"));
 /* Every gate combination; one eligible system resume only. */
 for(int mask=0;mask<32;mask++){
  reset(&q,&d);machine=mask&1;property=mask&2;q.mode=(mask&4)?USB_DR_MODE_PERIPHERAL:USB_DR_MODE_HOST;q.pm_suspended=mask&8;q.is_suspended=mask&16;
  if(!q.is_suspended)clock_live=3;
  CHECK(dwc3_qcom_pm_resume(&d)==0);bool selected=mask==31;
  CHECK(log_calls==(int)selected);CHECK(delay_calls==(selected?2:0));
  CHECK(get(QSCRATCH_GENERAL_CFG)==(selected?0x4009:0x4000));CHECK(get(QSCRATCH_HS_PHY_CTRL)==(selected?0x10100004:0x4));CHECK(get(QSCRATCH_SS_PHY_CTRL)==(selected?0x01000002:0x2));CHECK(!q.pm_suspended);
 }
 /* Existing runtime entry calls the unchanged inner helper directly. */
 reset(&q,&d);CHECK(dwc3_qcom_resume(&q,true)==0);CHECK(!log_calls&&!delay_calls&&get(QSCRATCH_GENERAL_CFG)==0x4000);CHECK(q.pm_suspended);
 for(int failure=0;failure<3;failure++){
  reset(&q,&d);fail_clk=failure;CHECK(dwc3_qcom_pm_resume(&d)==-EIO);CHECK(clock_calls==failure+1&&disable_calls==failure&&clock_live==0);CHECK(!icc_calls&&!reads&&!writes&&!log_calls&&!delay_calls);CHECK(q.is_suspended&&q.pm_suspended);
 }
 reset(&q,&d);icc_ret=-EINVAL;CHECK(dwc3_qcom_pm_resume(&d)==0);CHECK(log_calls==1&&delay_calls==2); /* retained warning-only ICC behavior */
 reset(&q,&d);wakeup=true;CHECK(dwc3_qcom_pm_resume(&d)==0);CHECK(!irq_disable_calls&&log_calls==1);
 reset(&q,&d);q.mode=USB_DR_MODE_HOST;wakeup=true;CHECK(dwc3_qcom_pm_resume(&d)==0);CHECK(irq_disable_calls==1&&!log_calls&&!delay_calls);
 reset(&q,&d);put(QSCRATCH_GENERAL_CFG,0x4009);put(QSCRATCH_HS_PHY_CTRL,0x10100004);put(QSCRATCH_SS_PHY_CTRL,0x01000002);
 CHECK(dwc3_qcom_pm_resume(&d)==0);CHECK(get(QSCRATCH_GENERAL_CFG)==0x4009&&get(QSCRATCH_HS_PHY_CTRL)==0x10100004&&get(QSCRATCH_SS_PHY_CTRL)==0x01000002);CHECK(log_calls==1);CHECK(dwc3_qcom_pm_resume(&d)==0);CHECK(log_calls==1&&delay_calls==2);
 printf("PASS %u assertions: exact parent resume/helpers, simulated register context and clocks\n",checks);return 0;
}
