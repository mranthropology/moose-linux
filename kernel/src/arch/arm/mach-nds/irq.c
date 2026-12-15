// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS / DSi ARM9 interrupt controller.
 *
 * Three registers: IME (master enable), IE (per-source enable) and IF
 * (latched requests, cleared by writing 1). Up to 32 sources: on the DS,
 * 0 = VBlank, 3-6 = timers 0-3, 12 = keypad, 18 = IPC receive FIFO;
 * the DSi adds more.
 *
 * The CPU's IRQ exception goes through the kernel's own vectors at 0 (ITCM),
 * not the BIOS handler, so set_handle_irq() is all that's needed.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqchip.h>
#include <linux/irqdomain.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <asm/exception.h>

#define NDS_IME		0x00
#define NDS_IE		0x08
#define NDS_IF		0x0c
#define NDS_NR_IRQS	32

static void __iomem *nds_irq_base;
static struct irq_domain *nds_irq_domain;

static void nds_irq_mask(struct irq_data *d)
{
	u32 ie = readl_relaxed(nds_irq_base + NDS_IE);

	writel_relaxed(ie & ~BIT(d->hwirq), nds_irq_base + NDS_IE);
}

static void nds_irq_unmask(struct irq_data *d)
{
	u32 ie = readl_relaxed(nds_irq_base + NDS_IE);

	writel_relaxed(ie | BIT(d->hwirq), nds_irq_base + NDS_IE);
}

static void nds_irq_ack(struct irq_data *d)
{
	writel_relaxed(BIT(d->hwirq), nds_irq_base + NDS_IF);
}

static struct irq_chip nds_irq_chip = {
	.name		= "NDS",
	.irq_mask	= nds_irq_mask,
	.irq_unmask	= nds_irq_unmask,
	.irq_ack	= nds_irq_ack,
};

static void __exception_irq_entry nds_handle_irq(struct pt_regs *regs)
{
	u32 pending;

	while ((pending = readl_relaxed(nds_irq_base + NDS_IE) &
			  readl_relaxed(nds_irq_base + NDS_IF)))
		generic_handle_domain_irq(nds_irq_domain, __ffs(pending));
}

static int nds_irq_map(struct irq_domain *d, unsigned int virq,
		       irq_hw_number_t hw)
{
	/* IF latches: level flow masks + acks first, so a new event re-latches */
	irq_set_chip_and_handler(virq, &nds_irq_chip, handle_level_irq);
	irq_set_probe(virq);
	return 0;
}

static const struct irq_domain_ops nds_irq_domain_ops = {
	.map	= nds_irq_map,
	.xlate	= irq_domain_xlate_onecell,
};

static int __init nds_irq_of_init(struct device_node *node,
				  struct device_node *parent)
{
	nds_irq_base = of_iomap(node, 0);
	if (!nds_irq_base)
		return -ENOMEM;

	/* Everything off and cleared, then the master switch on */
	writel_relaxed(0, nds_irq_base + NDS_IE);
	writel_relaxed(~0U, nds_irq_base + NDS_IF);
	writel_relaxed(1, nds_irq_base + NDS_IME);

	nds_irq_domain = irq_domain_create_linear(of_fwnode_handle(node),
						  NDS_NR_IRQS,
						  &nds_irq_domain_ops, NULL);
	if (!nds_irq_domain)
		return -ENOMEM;

	set_handle_irq(nds_handle_irq);
	return 0;
}
IRQCHIP_DECLARE(nds_irq, "nintendo,nds-irq", nds_irq_of_init);
