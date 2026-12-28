/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 * Transfer buffer between different modules
 *
 *
 ******************************************************************************
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
\******************************************************************************/

#if !defined(PUFFER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
#define PUFFER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_

#include "../GlobalDefinitions.h"
#include "Vector.h"
#include <iostream>

/* Classes ********************************************************************/
/* Buffer base class */
template<class TData> class CBuffer
{
public:
	CBuffer() : iBufferSize(0), bRequestFlag(false) {}
	virtual	~CBuffer() {}

	void			SetRequestFlag(const bool bNewRequestFlag)
						{bRequestFlag = bNewRequestFlag;}
	bool		GetRequestFlag() const {return bRequestFlag;}

	/* Virtual function to be declared by the derived object */
	virtual void				Init(const int iNewBufferSize);
	virtual CVectorEx<TData>*	Get(const int iRequestedSize) = 0;
	virtual CVectorEx<TData>*	QueryWriteBuffer() = 0;
	virtual void				Put(const int iOfferedSize) = 0;
	virtual void				Clear() = 0;
	virtual int					GetFillLevel() const = 0;
#ifdef DREAM_CH32H417
	/* Clear() intentionally retains capacity for desktop-style steady-state
	 * reuse.  The MCU also needs an explicit lifetime boundary so mutually
	 * exclusive acquisition and payload phases can share physical SRAM. */
	virtual void				ReleaseStorage();
#endif

protected:
	CVectorEx<TData>	vecBuffer;
	int					iBufferSize;

	bool			bRequestFlag;
};

/* Single block buffer */
template<class TData> class CSingleBuffer : public CBuffer<TData>
{
public:
	CSingleBuffer() : iFillLevel(0) {}
	CSingleBuffer(const int iNBufSize) {Init(iNBufSize);}
	virtual	~CSingleBuffer() {}

	virtual void				Init(const int iNewBufferSize);
	virtual CVectorEx<TData>*	Get(const int iRequestedSize);
	virtual CVectorEx<TData>*	QueryWriteBuffer() {return &(this->vecBuffer);}
	virtual void				Put(const int iOfferedSize);
	virtual void				Clear() {iFillLevel = 0;}
	virtual int					GetFillLevel() const {return iFillLevel;}
#ifdef DREAM_CH32H417
	virtual void ReleaseStorage() {
		CBuffer<TData>::ReleaseStorage();
		iFillLevel = 0;
	}
	/* Publish a block owned by an upstream module without allocating or
	 * copying a second transfer buffer. The owner keeps the storage live until
	 * Get() consumes this single block. */
	void AttachBlock(TData* pExternalData, const int iExternalSize) {
		this->vecBuffer.Attach(pExternalData, iExternalSize);
		this->iBufferSize = iExternalSize;
		iFillLevel = 0;
	}
#endif

protected:
	int iFillLevel;
};

/* Cyclic buffer */
template<class TData> class CCyclicBuffer : public CBuffer<TData>
{
public:
	enum EBufferState {BS_FULL, BS_EMPTY}; // BS: Buffer Status

	CCyclicBuffer() {Clear();}
	CCyclicBuffer(const int iNBufSize) {Init(iNBufSize);}
	virtual	~CCyclicBuffer() {}

	virtual void				Init(const int iNewBufferSize);
	virtual CVectorEx<TData>*	Get(const int iRequestedSize);
	virtual CVectorEx<TData>*	QueryWriteBuffer();
	virtual void				Put(const int iOfferedSize);
	virtual void				Clear();
	virtual int					GetFillLevel() const;
#ifdef DREAM_CH32H417
	virtual void ReleaseStorage() {
		CBuffer<TData>::ReleaseStorage();
		vecInOutBuffer.Free();
		iPut = iGet = 0;
		iBufferState = BS_EMPTY;
	}
	/* Bind the FIFO to linker-owned storage.  Init() then becomes a no-op when
	 * a producer requests this reviewed capacity, keeping large real-time
	 * transfer runways out of the fragmentation-sensitive Dream arena. */
	void AttachStorage(TData* pExternalData, const int iExternalSize) {
		this->vecBuffer.Attach(pExternalData, iExternalSize);
		this->iBufferSize = iExternalSize;
		vecInOutBuffer.Free();
		Clear();
	}
#endif

protected:
	CVectorEx<TData>	vecInOutBuffer;

	int					iPut;
	int					iGet;
	EBufferState		iBufferState;
};


/* Implementation *************************************************************/
template<class TData> void CBuffer<TData>::Init(const int iNewBufferSize)
{
	/* Assign buffer size */
	iBufferSize = iNewBufferSize;

	/* Allocate memory for data field */
	vecBuffer.Init(iBufferSize);
}

#ifdef DREAM_CH32H417
template<class TData> void CBuffer<TData>::ReleaseStorage()
{
	vecBuffer.Free();
	iBufferSize = 0;
	bRequestFlag = false;
}
#endif


/******************************************************************************\
* Single block buffer														   *
\******************************************************************************/
template<class TData> void CSingleBuffer<TData>::Init(const int iNewBufferSize)
{
	/* Only initialize buffer when size has changed, otherwise preserve data */
	if (iNewBufferSize != this->iBufferSize)
	{
		CBuffer<TData>::Init(iNewBufferSize);

		/* Reset buffer parameters (empty buffer) */
		iFillLevel = 0;
	}
}

template<class TData> CVectorEx<TData>* CSingleBuffer<TData>::Get(const int iRequestedSize)
{
	/* Get data */
#ifdef _DEBUG_DREAM
	if (iRequestedSize > iFillLevel)
	{
		DebugError("SingleBuffer Get()", "FillLevel",
			iFillLevel, "Requested size", iRequestedSize);
	}
#endif
    if (iRequestedSize > iFillLevel)
    {
        //std::cerr<<"SingleBuffer Get() FillLevel"<<iFillLevel<<" Requested size "<< iRequestedSize<<std::endl;
    }
	/* Block is read, buffer is now empty again */
	iFillLevel -= iRequestedSize;

	return &(this->vecBuffer);
}

template<class TData> void CSingleBuffer<TData>::Put(const int iOfferedSize)
{
	/* New Block was added, set new fill level */
	iFillLevel += iOfferedSize;

    if (iFillLevel > this->iBufferSize)
    {
        //std::cerr<<"SingleBuffer Put() FillLevel "<<iFillLevel<< " Buffer size"<< this->iBufferSize<<std::endl;
    }
#ifdef _DEBUG_DREAM
	if (iFillLevel > this->iBufferSize)
	{
		DebugError("SingleBuffer Put()", "FillLevel",
			iFillLevel, "Buffer size", this->iBufferSize);
	}
#endif
}


/******************************************************************************\
* Cyclic buffer																   *
\******************************************************************************/
template<class TData> void CCyclicBuffer<TData>::Init(const int iNewBufferSize)
{
	/* Only initialize buffer when size has changed, otherwise preserve data */
	if (iNewBufferSize != this->iBufferSize)
	{
		CBuffer<TData>::Init(iNewBufferSize);

		/* The MCU buffer exposes non-owning contiguous views into vecBuffer.
		 * Desktop DREAM keeps a second full-size shuttle vector here. */
#ifdef DREAM_CH32H417
		vecInOutBuffer.Free();
#else
		vecInOutBuffer.Init(iNewBufferSize);
#endif

		/* Reset buffer parameters (empty buffer) */
		iPut = 0;
		iGet = 0;
		iBufferState = BS_EMPTY;
	}
}

template<class TData> void CCyclicBuffer<TData>::Clear()
{
	/* Clear buffer by resetting the pointer */
	iPut = 0;
	iGet = 0;
	iBufferState = BS_EMPTY;
	this->bRequestFlag = false;
}

template<class TData> CVectorEx<TData>* CCyclicBuffer<TData>::Get(const int iRequestedSize)
{
#ifdef DREAM_CH32H417
	const int iAvailSpace = iPut - iGet;
	(void)iAvailSpace;
#ifdef _DEBUG_DREAM
	if (iAvailSpace < iRequestedSize)
		DebugError("Linear FIFO Get()", "FillLevel", iAvailSpace,
				   "Requested size", iRequestedSize);
#endif
	/* The next consumer owns this view only for its ProcessDataInternal call.
	 * No element copy and no second capacity-sized allocation are needed. */
	vecInOutBuffer.Attach(iRequestedSize == 0 ? nullptr :
						 &this->vecBuffer[iGet], iRequestedSize);
	iGet += iRequestedSize;
	if (iGet == iPut)
		iGet = iPut = 0;
	return &vecInOutBuffer;
#else
	int	i;
	int	iAvailSpace;
	int iElementCount;

	/* Test if enough data is available for reading */
	iAvailSpace = iPut - iGet;
	/* Test if wrap is needed */
	if ((iAvailSpace < 0) || ((iAvailSpace == 0) && (iBufferState == BS_FULL)))
		iAvailSpace += this->iBufferSize;

    if (iAvailSpace < iRequestedSize)
    {
        //std::cerr<<"CyclicBuffer Get() Available space "<<iAvailSpace<< " Requested size " << iRequestedSize<<std::endl;
    }
#ifdef _DEBUG_DREAM
	if (iAvailSpace < iRequestedSize)
	{
		DebugError("CyclicBuffer Get()", "Available space",
			iAvailSpace, "Requested size", iAvailSpace);
	}
#endif


	/* Get data ------------------------------------------------------------- */
	iElementCount = 0;

	/* Test if data can be read in one block */
	if (this->iBufferSize - iGet < iRequestedSize)
	{
		/* Data must be read in two portions */
		for (i = iGet; i < this->iBufferSize; i++)
		{
			vecInOutBuffer[iElementCount] = this->vecBuffer[i];
			iElementCount++;
		}
		for (i = 0; i < iRequestedSize - this->iBufferSize + iGet; i++)
		{
			vecInOutBuffer[iElementCount] = this->vecBuffer[i];
			iElementCount++;
		}
	}
	else
	{
		/* Data can be read in one block */
		for (i = iGet; i < iGet + iRequestedSize; i++)
		{
			vecInOutBuffer[iElementCount] = this->vecBuffer[i];
			iElementCount++;
		}
	}

	/* Adjust iGet pointer */
	iGet += iRequestedSize;
	if (iGet >= this->iBufferSize)
		iGet -= this->iBufferSize;

	/* Test if buffer is empty. If yes, set empty-flag */
	if ((iGet == iPut) && (iRequestedSize > 0))
		iBufferState = BS_EMPTY;

	return &vecInOutBuffer;
#endif
}

template<class TData> CVectorEx<TData>* CCyclicBuffer<TData>::QueryWriteBuffer()
{
#ifdef DREAM_CH32H417
	/* Keep live data contiguous. In the common pipeline case the FIFO was
	 * drained and this loop is skipped; partial drains pay one compacting copy
	 * instead of a copy on every Get and every Put. */
	if (iGet != 0)
	{
		const int iLive = iPut - iGet;
		for (int i = 0; i < iLive; ++i)
			this->vecBuffer[i] = this->vecBuffer[iGet + i];
		iGet = 0;
		iPut = iLive;
	}
	vecInOutBuffer.Attach(iPut == this->iBufferSize ? nullptr :
						 &this->vecBuffer[iPut], this->iBufferSize - iPut);
	return &vecInOutBuffer;
#else
	return &vecInOutBuffer;
#endif
}

template<class TData> void CCyclicBuffer<TData>::Put(const int iOfferedSize)
{
#ifdef DREAM_CH32H417
#ifdef _DEBUG_DREAM
	if (this->iBufferSize - iPut < iOfferedSize)
		DebugError("Linear FIFO Put()", "Available space",
				   this->iBufferSize - iPut, "Offered size", iOfferedSize);
#endif
	iPut += iOfferedSize;
	iBufferState = iPut == this->iBufferSize ? BS_FULL : BS_EMPTY;
#else
	int	iAvailSpace;
	int	i;
	int iElementCount;

	/* Test if enough data is available for writing */
	iAvailSpace = iGet - iPut;
	/* Test if wrap is needed */
	if ((iAvailSpace < 0) || ((iAvailSpace == 0) && (iBufferState == BS_EMPTY)))
		iAvailSpace += this->iBufferSize;

#ifdef _DEBUG_DREAM
	if (iAvailSpace < iOfferedSize)
	{
		DebugError("CyclicBuffer Put()", "Available space",
			iAvailSpace, "Offered size", iOfferedSize);
	}
#endif
    if (iAvailSpace < iOfferedSize) {
        //std::cerr<<"CyclicBuffer Put() Available space"<<iAvailSpace<< "Offered size"<< iOfferedSize<<std::endl;
    }


	/* Put data ------------------------------------------------------------- */
    iElementCount = 0;

	/* Test if data can be written in one block */
	if (this->iBufferSize - iPut < iOfferedSize)
	{
		/* Data must be written in two steps */
		for (i = iPut; i < this->iBufferSize; i++)
		{
			this->vecBuffer[i] = vecInOutBuffer[iElementCount];
			iElementCount++;
		}
		for (i = 0; i < iOfferedSize - this->iBufferSize + iPut; i++)
		{
			this->vecBuffer[i] = vecInOutBuffer[iElementCount];
			iElementCount++;
		}
	}
	else
	{
		/* Data can be written in one block */
		for (i = iPut; i < iPut + iOfferedSize; i++)
		{
			this->vecBuffer[i] = vecInOutBuffer[iElementCount];
			iElementCount++;
		}
	}

	/* Adjust iPut pointer */
	iPut += iOfferedSize;
	if (iPut >= this->iBufferSize)
		iPut -= this->iBufferSize;

	/* Test if buffer is full. If yes, set full-flag */
	if ((iGet == iPut) && (iOfferedSize > 0))
		iBufferState = BS_FULL;
#endif
}

template<class TData> int CCyclicBuffer<TData>::GetFillLevel() const
{
#ifdef DREAM_CH32H417
	return iPut - iGet;
#else
	int iFillLevel;

	/* Calculate the available data in the buffer. Test if wrap is needed!
	   Take into account the flag-information (full or empty buffer) */
	iFillLevel = iPut - iGet;
	if ((iFillLevel == 0) && (iBufferState == BS_FULL))
		iFillLevel = this->iBufferSize;
	if (iFillLevel < 0)
		iFillLevel += this->iBufferSize;	/* Wrap around */

	return iFillLevel;
#endif
}


#endif // !defined(PUFFER_H__3B0BA660_CA63_4344_BB2B_23E7A0D31912__INCLUDED_)
