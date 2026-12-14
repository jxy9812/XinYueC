#ifdef USE_STDPERIPH_DRIVER
#include"XSwitchDeviceSTM32.h"
#include"XMemory.h"
static bool VXIODevice_open(XSwitchDeviceSTM32 *sw, XIODeviceBaseMode mode);
static size_t VXIODevice_write(XSwitchDeviceSTM32 *sw, const char* data, size_t maxSize);//写入
static size_t VXIODevice_read(XSwitchDeviceSTM32 *sw, char* data, size_t maxSize);//读取
static void VXIODevice_close(XSwitchDeviceSTM32 *sw);
XVtable *XSwitchDeviceSTM32_class_init()
{
	XVTABLE_INIT_DEFAULT_SIZE(XSWITCHDEVICESTM32_VTABLE_SIZE)
	/* 类名（对标 metaObject()->className()）：INIT_DEFAULT_SIZE 不带类型
	 * 参数，必须显式登记，否则 XObject_className 回落 "XObject"、
	 * inherits("XSwitchDeviceSTM32") 永假。 */
	XCLASS_SET_CLASS_NAME_DEFAULT("XSwitchDeviceSTM32");
	//继承类
	XVTABLE_INHERIT_DEFAULT(XSwitchDeviceBase_class_init());
	// void* table[] = { VXSwitchDevice_setState,VXSwitchDevice_getState };
	// //追加虚函数
	// XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
	//重载
	XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Open,VXIODevice_open);
	XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Write,VXIODevice_write);
	XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Read,VXIODevice_read);
	XVTABLE_OVERLOAD_DEFAULT(EXIODevice_Close,VXIODevice_close);
	XCLASS_SHOW_SIZE_DEFAULT(XSwitchDeviceSTM32);
	return XVTABLE_DEFAULT;
}
void XSwitchDeviceSTM32_init(XSwitchDeviceSTM32 *sw)
{
	if (sw == NULL)
    	return;
	XMemset(((XSwitchDeviceBase*)sw) + 1, 0, sizeof(XSwitchDeviceSTM32) - sizeof(XSwitchDeviceBase));
	XSwitchDeviceBase_init(sw);
	XClassGetVtable(sw) = XSwitchDeviceSTM32_class_init();
}
//启用了F4系列
#ifdef STM32F40_41xxx
#include"stm32f4xx.h"
XSwitchDeviceSTM32 *XSwitchDeviceSTM32_create_ex(XMemoryType memory, XSwitchGPIO *gpio)
{
	XSwitchDeviceSTM32 * sw=XMemory_malloc(sizeof(XSwitchDeviceSTM32), memory);
	if(sw==NULL)
		return NULL;
	XSwitchDeviceSTM32_init(sw);
	sw->m_gpio=*gpio;
	Set_Class_Memory(sw, memory); Set_Class_IsHeap(sw, true);
    return sw;
}
bool VXIODevice_open(XSwitchDeviceSTM32 *sw, XIODeviceBaseMode mode)
{
	if (XIODevice_isOpen(sw))
     	return true;//已经打开了
	if(!(mode&XIODevice_ReadOnly||mode&XIODevice_WriteOnly))
    	return false;
	GPIO_InitTypeDef GPIO_InitStructure; //定义结构体变量
	RCC_AHB1PeriphClockCmd(sw->m_gpio.GPIO_Clock,ENABLE); //使能端口时钟
	if(mode&XIODevice_ReadOnly)
	{
		GPIO_InitStructure.GPIO_Mode=GPIO_Mode_IN; //输入模式
	}
	else if(mode&XIODevice_WriteOnly)
	{
		GPIO_InitStructure.GPIO_Mode=GPIO_Mode_OUT; //输出模式
		GPIO_InitStructure.GPIO_Speed=GPIO_Speed_100MHz;//速度为100M
		GPIO_InitStructure.GPIO_OType=GPIO_OType_PP;//推挽输出
	}
	GPIO_InitStructure.GPIO_Pin=sw->m_gpio.GPIO_Pin_X;//管脚设置
	GPIO_InitStructure.GPIO_PuPd=sw->m_gpio.GPIO_PuPd;//下拉 低电平
	GPIO_Init(sw->m_gpio.GPIOX,&GPIO_InitStructure); //初始化结构体
	//输出模式下设置默认电平
	if(mode&XIODevice_WriteOnly)
	{
		if(sw->m_gpio.GPIO_PuPd==GPIO_PuPd_DOWN)
		{
			GPIO_ResetBits(sw->m_gpio.GPIOX,sw->m_gpio.GPIO_Pin_X);//初始化当前是低电平
			//sw->m_class.m_state=false;
		}
		else if(sw->m_gpio.GPIO_PuPd==GPIO_PuPd_UP)
		{
			GPIO_SetBits(sw->m_gpio.GPIOX,sw->m_gpio.GPIO_Pin_X);//初始化当前是高电平
			//sw->m_class.m_state=true;
		}
	}
	((XIODevice*)sw)->m_openMode=mode;
	return true;
}

size_t VXIODevice_write(XSwitchDeviceSTM32 *sw, const char *data, size_t maxSize)
{
	if(((XIODevice*)sw)->m_openMode&XIODevice_WriteOnly)
	{
		GPIO_WriteBit(sw->m_gpio.GPIOX,sw->m_gpio.GPIO_Pin_X,*((bool*)data));
		return 1;
	}
    return 0;
}

size_t VXIODevice_read(XSwitchDeviceSTM32 *sw, char *data, size_t maxSize)
{
    if(((XIODevice*)sw)->m_openMode&XIODevice_ReadOnly)
	{
		*((bool*)data)=GPIO_ReadInputDataBit(sw->m_gpio.GPIOX,sw->m_gpio.GPIO_Pin_X);
		return 1;
	}
	else  if(((XIODevice*)sw)->m_openMode&XIODevice_WriteOnly)
	{
		*((bool*)data)=GPIO_ReadOutputDataBit(sw->m_gpio.GPIOX,sw->m_gpio.GPIO_Pin_X);
		return 1;
	}
    return 0;
}

void VXIODevice_close(XSwitchDeviceSTM32 *sw)
{
	if(XIODevice_isOpen(sw))
	{
		XSwitchDeviceBase_setState_base(sw,false);
	}
}

#endif
#endif
